/**
  ******************************************************************************
  * @file    LwIP/LwIP_IAP/Src/tftpserver.c
  * @author  MCD Application Team
  * @brief   basic tftp server implementation for IAP (only Write Req supported)
  ******************************************************************************
  * @attention
  *
  * <h2><center>&copy; Copyright (c) 2017 STMicroelectronics.
  * All rights reserved.</center></h2>
  *
  * This software component is licensed by ST under BSD 3-Clause license,
  * the "License"; You may not use this file except in compliance with the
  * License. You may obtain a copy of the License at:
  *                        opensource.org/licenses/BSD-3-Clause
  *
  ******************************************************************************
  */

/* Includes ------------------------------------------------------------------*/
#include "tftpserver.h"
#include "flexspi_nor_flash.h"
#include <string.h>
#include <stdio.h>
#include "lwip/sys.h"
#include "configuration.h"
#include "extern.h"
#include "safety/watchdog.h"

/*
 * Remora configuration upload (TFTP write request).
 *
 * Safety rules (review findings K1 / H1 / H2):
 *  - An upload is only accepted while LinuxCNC is NOT connected (comms status false, no WRITE pending) and no other
 *    upload runs. From then on the comms are locked: LinuxCNC gets PRU_ESTOP, the outputs stay off until the reset.
 *  - Once accepted the board is in "config upload" mode (configUploadActive): the DMA stepgen is stopped gracefully,
 *    the watchdog runs on with a long timeout, the base / servo threads are stopped and the main state machine will not start the
 *    DMA stepgen again. The mode ALWAYS ends with a reset (done in the main loop):
 *      - upload complete  -> check, store, read back, then the last ACK. The connection stays open for a while to repeat
 *                            this ACK in case it was lost (D-9), then reset. Any error: TFTP error instead of the
 *                            ACK (the upload script fails), reset with the old configuration
 *      - upload aborted / flash error / too large -> reset with the old configuration
 *      - no packet for CONFIG_UPLOAD_TIMEOUT_MS -> reset with the old configuration
 *  - The upload area is 2 sectors (8 kB). Larger files are rejected instead of being written into flash that was not
 *    erased (and from block 128 on into the stored configuration at JSON_STORAGE_ADDRESS).
 *  - Flash erase / program run with interrupts disabled (flexspi_nor_flash_ops.c).
 */

/* Private define ------------------------------------------------------------*/
#define TFTP_UPLOAD_AREA_SIZE   (2U * SECTOR_SIZE)
#define TFTP_UPLOAD_MAX_BLOCKS  (TFTP_UPLOAD_AREA_SIZE / TFTP_DATA_LEN_MAX)     // 16 data blocks of 512 bytes

// After the last ACK the connection stays open (RFC1350): the client repeats the last block if the ACK was lost.
#define TFTP_LAST_ACK_WAIT_MS   3500U       // after each last ACK, longer than the timeout of upload_config.py (3 s)
#define TFTP_LAST_ACK_MAX_MS    10000U      // limit since the configuration was stored, however often the client repeats

/* Private variables ---------------------------------------------------------*/
static uint32_t Flash_Write_Address;
static struct udp_pcb *UDPpcb;

// the running upload: client address / port of its WRQ, data connection and its state (for a repeated WRQ)
static ip_addr_t              s_uploadClientIp;
static u16_t                  s_uploadClientPort = 0U;
static struct udp_pcb        *s_uploadPcb  = NULL;
static tftp_connection_args  *s_uploadArgs = NULL;

// the configuration is stored and acknowledged, the connection only repeats the last ACK
static bool                   s_uploadStored = false;
static uint32_t               s_storedMs     = 0U;       // sys_now() of the first last ACK
static uint32_t               s_lastAckMs    = 0U;       // sys_now() of the latest one
static __IO uint32_t total_count=0;


/* Private function prototypes -----------------------------------------------*/

static void IAP_wrq_recv_callback(void *_args, struct udp_pcb *upcb, struct pbuf *pkt_buf,
                        const ip_addr_t *addr, u16_t port);

static int IAP_tftp_process_write(struct udp_pcb *upcb, const ip_addr_t *to, int to_port);

static void IAP_tftp_recv_callback(void *arg, struct udp_pcb *Upcb, struct pbuf *pkt_buf,
                        const ip_addr_t *addr, u16_t port);

static void IAP_tftp_cleanup_wr(struct udp_pcb *upcb, tftp_connection_args *args);
static void IAP_tftp_finish(void);
static void IAP_tftp_set_opcode(char *buffer, tftp_opcode opcode);
static void IAP_tftp_set_block(char* packet, u16_t block);
static err_t IAP_tftp_send_ack_packet(struct udp_pcb *upcb, const ip_addr_t *to, int to_port, int block);
static void IAP_tftp_send_error(struct udp_pcb *upcb, const ip_addr_t *to, int to_port, tftp_errorcode code, const char *msg);
static void IAP_tftp_abort(struct udp_pcb *upcb, tftp_connection_args *args, const ip_addr_t *to, int to_port,
                        tftp_errorcode code, const char *msg);

/* Private functions ---------------------------------------------------------*/


/**
  * @brief Sets the TFTP opcode
  * @param  buffer: pointer on the TFTP packet
  * @param  opcode: TFTP opcode
  * @retval None
  */
static void IAP_tftp_set_opcode(char *buffer, tftp_opcode opcode)
{
  buffer[0] = 0;
  buffer[1] = (u8_t)opcode;
}

/**
  * @brief Sets the TFTP block number
  * @param packet: pointer on the TFTP packet
  * @param  block: block number
  * @retval None
  */
static void IAP_tftp_set_block(char* packet, u16_t block)
{
  packet[2] = (char)((block >> 8) & 0xFFU);
  packet[3] = (char)(block & 0xFFU);
}

/**
  * @brief Sends TFTP ACK packet
  * @param upcb: pointer on udp_pcb structure
  * @param to: pointer on the receive IP address structure
  * @param to_port: receive port number
  * @param block: block number
  * @retval: err_t: error code
  */
static err_t IAP_tftp_send_ack_packet(struct udp_pcb *upcb, const ip_addr_t *to, int to_port, int block)
{
  err_t err;
  struct pbuf *pkt_buf; /* Chain of pbuf's to be sent */

  /* create the maximum possible size packet that a TFTP ACK packet can be */
  char packet[TFTP_ACK_PKT_LEN];

  memset(packet, 0, TFTP_ACK_PKT_LEN *sizeof(char));

  /* define the first two bytes of the packet */
  IAP_tftp_set_opcode(packet, TFTP_ACK);

  /* Specify the block number being ACK'd (RFC1350: a WRQ is answered with block 0) */
  IAP_tftp_set_block(packet, (u16_t)block);

  /* PBUF_TRANSPORT - specifies the transport layer */
  pkt_buf = pbuf_alloc(PBUF_TRANSPORT, TFTP_ACK_PKT_LEN, PBUF_POOL);

  if (!pkt_buf)      /*if the packet pbuf == NULL exit and EndTransfertransmission */
  {
    return ERR_MEM;
  }

  /* Copy the original data buffer over to the packet buffer's payload */
  memcpy(pkt_buf->payload, packet, TFTP_ACK_PKT_LEN);

  /* Sending packet by UDP protocol */
  err = udp_sendto(upcb, pkt_buf, to, (u16_t)to_port);

  /* free the buffer pbuf */
  pbuf_free(pkt_buf);

  return err;
}

/**
  * @brief Sends a TFTP ERROR packet (RFC1350), the client then stops the transfer and shows the message
  */
static void IAP_tftp_send_error(struct udp_pcb *upcb, const ip_addr_t *to, int to_port, tftp_errorcode code, const char *msg)
{
  const size_t msgLen = strlen(msg);
  struct pbuf *pkt_buf = pbuf_alloc(PBUF_TRANSPORT, (u16_t)(TFTP_DATA_PKT_HDR_LEN + msgLen + 1U), PBUF_RAM);

  if (pkt_buf == NULL)
  {
    return;
  }

  uint8_t *b = (uint8_t *)pkt_buf->payload;
  b[0] = 0U;
  b[1] = (uint8_t)TFTP_ERROR;
  b[2] = 0U;
  b[3] = (uint8_t)code;
  memcpy(&b[4], msg, msgLen + 1U);           // including the terminating 0

  udp_sendto(upcb, pkt_buf, to, (u16_t)to_port);
  pbuf_free(pkt_buf);

  printf("TFTP upload rejected / aborted: %s\n", msg);
}

/**
  * @brief Aborts a running upload: error to the client, connection closed, the main loop resets the board
  *        (the threads were stopped for the upload, the old configuration is used after the reset)
  */
static void IAP_tftp_abort(struct udp_pcb *upcb, tftp_connection_args *args, const ip_addr_t *to, int to_port,
                        tftp_errorcode code, const char *msg)
{
  IAP_tftp_send_error(upcb, to, to_port, code, msg);
  IAP_tftp_cleanup_wr(upcb, args);
  configUploadAbort = true;
}

// Wait until the servo thread has switched everything off after comms->lock(): two complete passes. False if it runs
// no more although it has been started. If it never ran, no output has been switched on yet.
static bool IAP_tftp_wait_outputs_off(void)
{
  if ((comms == nullptr) || (comms->getServoTicks() == 0U))
  {
    return true;
  }

  const uint32_t start = comms->getServoTicks();
  for (uint32_t us = 0U; us <= (4U * 1000000U) / servo_freq; us += 100U)      // at most 4 servo periods
  {
    if ((uint32_t)(comms->getServoTicks() - start) >= 2U)
    {
      return true;
    }
    SDK_DelayAtLeastUs(100U, SystemCoreClock);
  }
  return false;
}

/**
  * @brief  Processes data transfers after a TFTP write request
  * @param  _args: used as pointer on TFTP connection args
  * @param  upcb: pointer on udp_pcb structure
  * @param pkt_buf: pointer on a pbuf stucture
  * @param ip_addr: pointer on the receive IP_address structure
  * @param port: receive port address
  * @retval None
  */
static void IAP_wrq_recv_callback(void *_args, struct udp_pcb *upcb, struct pbuf *pkt_buf, const ip_addr_t *addr, u16_t port)
{
  tftp_connection_args *args = (tftp_connection_args *)_args;
  uint8_t  pkt[TFTP_DATA_PKT_LEN_MAX];
  uint32_t data_buffer[TFTP_DATA_LEN_MAX / sizeof(uint32_t)];      // word aligned for the FlexSPI TX FIFO
  status_t status;

  if (pkt_buf == NULL)
  {
    return;
  }

  // RFC1350 transfer ID: only the client of the running upload may talk on this connection. A packet from anyone
  // else neither writes flash nor keeps the upload alive (configUploadLastActivity).
  if ((port != s_uploadClientPort) || !ip_addr_cmp(addr, &s_uploadClientIp))
  {
    pbuf_free(pkt_buf);
    IAP_tftp_send_error(upcb, addr, port, TFTP_ERR_UKNOWN_TRANSFER_ID, "unknown transfer ID");
    return;
  }

  // copy the whole datagram (works for chained pbufs too), then the pbuf is not needed any more
  const u16_t len = pkt_buf->tot_len;
  if ((len < TFTP_DATA_PKT_HDR_LEN) || (len > TFTP_DATA_PKT_LEN_MAX) ||
      (pbuf_copy_partial(pkt_buf, pkt, len, 0) != len))
  {
    pbuf_free(pkt_buf);
    return;                                  // malformed: ignore, the client repeats or times out
  }
  pbuf_free(pkt_buf);

  const u16_t opcode  = (u16_t)(((u16_t)pkt[0] << 8) | pkt[1]);
  const u16_t block   = (u16_t)(((u16_t)pkt[2] << 8) | pkt[3]);
  const u16_t dataLen = (u16_t)(len - TFTP_DATA_PKT_HDR_LEN);

  if (s_uploadStored)
  {
    if (opcode == (u16_t)TFTP_ERROR)
    {
      // the client gave up, but the new configuration is stored and active after the reset: not an abort
      IAP_tftp_finish();
    }
    else if ((opcode == (u16_t)TFTP_DATA) && (block == (u16_t)args->block))
    {
      // the last ACK was lost: send it again, check and write nothing. Any other packet does not keep the board waiting.
      IAP_tftp_send_ack_packet(upcb, addr, port, args->block);
      s_lastAckMs = sys_now();
      configUploadLastActivity = s_lastAckMs;
    }
    return;
  }

  configUploadLastActivity = sys_now();

  if (opcode == (u16_t)TFTP_ERROR)
  {
    // the client gave up
    printf("TFTP upload aborted by the client\n");
    IAP_tftp_cleanup_wr(upcb, args);
    configUploadAbort = true;
    return;
  }

  if (opcode != (u16_t)TFTP_DATA)
  {
    return;                                  // nothing else is valid on the data connection
  }

  if (block != (u16_t)(args->block + 1))
  {
    // duplicate / retransmitted block (our ACK was lost): acknowledge the last block again, write nothing
    IAP_tftp_send_ack_packet(upcb, addr, port, args->block);
    return;
  }

  if (dataLen > 0U)
  {
    // the upload area has room for TFTP_UPLOAD_MAX_BLOCKS blocks only (2 erased sectors)
    if ((uint32_t)args->block >= TFTP_UPLOAD_MAX_BLOCKS)
    {
      IAP_tftp_abort(upcb, args, addr, port, TFTP_ERR_DISKFULL, "configuration file too large (max. 8 kB)");
      return;
    }

    memset(data_buffer, 0x0, sizeof(data_buffer));
    memcpy(data_buffer, &pkt[TFTP_DATA_PKT_HDR_LEN], dataLen);

    total_count += dataLen;

    const uint32_t address = Flash_Write_Address + (uint32_t)args->block * TFTP_DATA_LEN_MAX;

    watchdogRefresh();

    // A TFTP block is 512 bytes = 2 x 256 byte pages
    status = flexspi_nor_flash_page_program(FLEXSPI, address, &data_buffer[0]);
    if (status == kStatus_Success)
    {
      status = flexspi_nor_flash_page_program(FLEXSPI, address + FLASH_PAGE_SIZE, &data_buffer[FLASH_PAGE_SIZE / sizeof(uint32_t)]);
    }
    if (status != kStatus_Success)
    {
      IAP_tftp_abort(upcb, args, addr, port, TFTP_ERR_NOTDEFINED, "flash page program failure");
      return;
    }

    (args->tot_bytes) += dataLen;
  }

  /* A block with less than 512 data bytes is the last one (an empty block ends a file that is a multiple of 512) */
  const bool lastBlock = (dataLen < TFTP_DATA_LEN_MAX);

  // The last ACK tells the client that the new configuration is active: check, store and read back first (B-5). Takes
  // up to ~1 s (erase 2 x max. 400 ms), the client repeats after 3 s. A repeated last block only gets this ACK again.
  if (lastBlock)
  {
    printf("TFTP upload complete: %d bytes\n", args->tot_bytes);
    watchdogRefresh();
    if (checkJson() <= 0)
    {
      IAP_tftp_abort(upcb, args, addr, port, TFTP_ERR_NOTDEFINED, "configuration invalid (length, CRC, JSON, key or thread)");
      return;
    }
    if (!moveJson())
    {
      IAP_tftp_abort(upcb, args, addr, port, TFTP_ERR_NOTDEFINED, "configuration not stored (flash)");
      return;
    }
  }

  /* update our block number to match the block number just received */
  args->block++;

  /* Send the appropriate ACK pkt*/
  IAP_tftp_send_ack_packet(upcb, addr, port, args->block);

  if (lastBlock)
  {
    // the reset has to wait until the client had the time to repeat the block, see IAP_tftp_poll()
    s_uploadStored = true;
    s_storedMs     = sys_now();              // storing took a while
    s_lastAckMs    = s_storedMs;
    configUploadLastActivity = s_storedMs;
  }
}

/**
  * @brief  Ends a stored upload: connection closed, the main loop resets the board
  */
static void IAP_tftp_finish(void)
{
  s_uploadStored = false;
  IAP_tftp_cleanup_wr(s_uploadPcb, s_uploadArgs);
  newJson = true;
}


/**
  * @brief  Processes TFTP write request
  * @param  to: pointer on the receive IP address
  * @param  to_port: receive port number
  * @retval None
  */
static int IAP_tftp_process_write(struct udp_pcb *upcb, const ip_addr_t *to, int to_port)
{
  tftp_connection_args *args = NULL;

  args = (tftp_connection_args*)mem_malloc(sizeof *args);
  if (!args)
  {
    IAP_tftp_send_error(upcb, to, to_port, TFTP_ERR_NOTDEFINED, "out of memory");
    udp_remove(upcb);
    return 0;
  }

  args->op = TFTP_WRQ;
  args->to_ip.addr = to->addr;
  args->to_port = to_port;
  /* the block # used as a positive response to a WRQ is _always_ 0!!! (see RFC1350)  */
  args->block = 0;
  args->tot_bytes = 0;

  // remember the client: a repeated WRQ of this client (it did not get our first ACK yet) is not a new upload
  ip_addr_copy(s_uploadClientIp, *to);
  s_uploadClientPort = (u16_t)to_port;
  s_uploadPcb        = upcb;
  s_uploadArgs       = args;
  s_uploadStored     = false;

  // From here on the board is in config upload mode. It ALWAYS ends with a reset (main loop).
  configUploadAbort        = false;
  configUploadLastActivity = sys_now();
  configUploadActive       = true;

  // status false from now on, whatever LinuxCNC still sends (B-6): the servo thread switches outputs and spindle off
  if (comms != nullptr)
  {
    comms->lock(LOCK_UPLOAD);
  }

  /* set callback for receives on this UDP PCB (Protocol Control Block) */
  udp_recv(upcb, IAP_wrq_recv_callback, args);

  total_count =0;

  // Get ready to upload configuration
  printf("\nReceiving new configuration. Stopping threads..\n");

  // 1. DMA stepgen first, gracefully (needs its interrupt and the servo thread watchdog feed still running)
  if (hasDMAthread && DMAthreadRunning)
  {
	  dmaThread->stopThread();
	  DMAthreadRunning = false;
  }

  // 2. the watchdog is fed by the servo thread, which is stopped next, and a sector erase blocks all interrupts
  //    for up to some 100 ms: long timeout instead of switching it off (review M4). From now on the main loop and
  //    the flash code refresh it; a hanging flash ends in a reset instead of a dead board.
  //    The servo thread keeps feeding until step 3, only the 2 ms clock measurement ignores it.
  //    No long timeout possible: off as before (the upload ends in a reset). If it cannot be switched off either, it
  //    would reset the chip in the middle of an erase: no upload.
  if (!watchdogLongTimeout(WATCHDOG_UPLOAD_TIMEOUT_MS) && !watchdogStop())
  {
    IAP_tftp_abort(upcb, args, to, to_port, TFTP_ERR_NOTDEFINED, "watchdog cannot be reconfigured");
    return -1;
  }

  // all commands to 0 before the threads stop (review M5): the servo thread already applies the safe output state
  // because the comms status is false, this makes sure nothing old is left in the command buffer
  {
    const uint32_t primask = DisableGlobalIRQ();
    for (uint32_t i = 0; i < sizeof(rxData.rxBuffer); i++)
    {
      rxData.rxBuffer[i] = 0;
    }
    EnableGlobalIRQ(primask);
  }

  // 3. timer threads, only after the servo thread has written the safe state to the outputs and the spindle PWM (they
  //    keep their last value when the thread stops)
  if (!IAP_tftp_wait_outputs_off())
  {
    IAP_tftp_abort(upcb, args, to, to_port, TFTP_ERR_NOTDEFINED, "servo thread does not respond");
    return -1;
  }
  if (hasBaseThread) baseThread->stopThread();
  if (hasServoThread) servoThread->stopThread();

  if (hasQDC)
  {
	  printf("\nDisabling Index Irqs Gpio Interrupts.\n");
	  for(uint8_t i=0; i<MAX_INST_QDC_MOD;i++)
	  {
		  if(qdc[i]==nullptr)
			  continue;							// ENC 2 may be used without ENC 1
		  qdc[i]->disableInterrupt();
	  }
  }


  /* init flash */
  flexspi_nor_flash_init(FLEXSPI);

  /* Enter quad mode. */
  status_t status = flexspi_nor_enable_quad_mode(FLEXSPI);
  if (status != kStatus_Success)
  {
      IAP_tftp_abort(upcb, args, to, to_port, TFTP_ERR_NOTDEFINED, "flash quad mode failure");
      return -1;
  }

  Flash_Write_Address = JSON_UPLOAD_ADDRESS;

  /* erase user flash area - 2 sectors [2 x 4KB] */
  for (uint32_t i = 0U; i < (TFTP_UPLOAD_AREA_SIZE / SECTOR_SIZE); i++)
  {
      watchdogRefresh();
      status = flexspi_nor_flash_erase_sector(FLEXSPI, Flash_Write_Address + (i * SECTOR_SIZE));
      if (status != kStatus_Success)
      {
          IAP_tftp_abort(upcb, args, to, to_port, TFTP_ERR_NOTDEFINED, "flash erase failure");
          return -1;
      }
  }

  watchdogRefresh();
  configUploadLastActivity = sys_now();      // the erase took a while

  /* initiate the write transaction by sending the first ack */
  IAP_tftp_send_ack_packet(upcb, to, to_port, args->block);

  return 0;
}


/**
  * @brief  Processes traffic received on UDP port 69
  * @param  args: pointer on tftp_connection arguments
  * @param  upcb: pointer on udp_pcb structure
  * @param  pbuf: pointer on packet buffer
  * @param  addr: pointer on the receive IP address
  * @param  port: receive port number
  * @retval None
  */
static void IAP_tftp_recv_callback(void *arg, struct udp_pcb *upcb, struct pbuf *pkt_buf,
                        const ip_addr_t *addr, u16_t port)
{
  (void)arg;
  (void)upcb;

  struct udp_pcb *upcb_tftp_data;
  uint8_t hdr[TFTP_OPCODE_LEN];

  if (pkt_buf == NULL)
  {
    return;
  }

  // only write requests are supported, everything else is ignored
  const bool isWrq = (pkt_buf->tot_len >= TFTP_OPCODE_LEN) &&
                     (pbuf_copy_partial(pkt_buf, hdr, TFTP_OPCODE_LEN, 0) == TFTP_OPCODE_LEN) &&
                     (hdr[0] == 0U) && (hdr[1] == (uint8_t)TFTP_WRQ);
  pbuf_free(pkt_buf);

  if (!isWrq)
  {
    return;
  }

  // Repeated WRQ of the client that started the running upload (e.g. the flash erase took longer than its
  // retransmit timeout): not a second upload. As long as no data block has arrived, ACK 0 is sent again from the
  // data connection (in case the first one was lost); later repeats are ignored.
  if (configUploadActive && (s_uploadPcb != NULL) && (port == s_uploadClientPort) &&
      ip_addr_cmp(addr, &s_uploadClientIp))
  {
    if ((s_uploadArgs != NULL) && (s_uploadArgs->block == 0))
    {
      IAP_tftp_send_ack_packet(s_uploadPcb, addr, port, 0);
    }
    return;
  }

  /* create new UDP PCB structure */
  upcb_tftp_data = udp_new();
  if (!upcb_tftp_data)
  {
    /* Error creating PCB. Out of Memory  */
    return;
  }

  /* bind to port 0 to receive next available free port */
  /* NOTE:  This is how TFTP works.  There is a UDP PCB for the standard port
  * 69 which al transactions begin communication on, however, _all_ subsequent
  * transactions for a given "stream" occur on another port  */
  if (udp_bind(upcb_tftp_data, IP_ADDR_ANY, 0) != ERR_OK)
  {
    udp_remove(upcb_tftp_data);
    return;
  }

  if (configUploadActive)
  {
    IAP_tftp_send_error(upcb_tftp_data, addr, port, TFTP_ERR_ACCESS_VIOLATION, "upload already in progress");
    udp_remove(upcb_tftp_data);
    return;
  }

  // never stop the machine in the middle of a job: LinuxCNC must be stopped first (the release ends
  // COMMS_TIMEOUT_MS after the last packet, in servo periods). Ready for the release and the last steps after it count, too.
  if ((comms != nullptr) && comms->inUse())
  {
    IAP_tftp_send_error(upcb_tftp_data, addr, port, TFTP_ERR_ACCESS_VIOLATION, "LinuxCNC is connected - stop LinuxCNC first");
    udp_remove(upcb_tftp_data);
    return;
  }

  /* Start the TFTP write mode*/
  IAP_tftp_process_write(upcb_tftp_data, addr, port);
}


/**
  * @brief  disconnect and close the connection
  * @param  upcb: pointer on udp_pcb structure
  * @param  args: pointer on tftp_connection arguments
  * @retval None
  */
static void IAP_tftp_cleanup_wr(struct udp_pcb *upcb, tftp_connection_args *args)
{
  /* Free the tftp_connection_args structure */
  if (args != NULL)
  {
    mem_free(args);
  }

  // the upload connection is gone (the upload mode itself stays active until the reset in the main loop)
  if ((upcb == s_uploadPcb) || (args == s_uploadArgs))
  {
    s_uploadPcb  = NULL;
    s_uploadArgs = NULL;
  }

  /* Disconnect the udp_pcb */
  udp_disconnect(upcb);

  /* close the connection */
  udp_remove(upcb);

  /* reset the callback function */
  udp_recv(UDPpcb, IAP_tftp_recv_callback, NULL);

}

/* Global functions ---------------------------------------------------------*/

/**
  * @brief  Ends the wait after the last ACK. Called by the main loop during an upload, before it checks newJson.
  * @param  None
  * @retval None
  */
void IAP_tftp_poll(void)
{
  if (!s_uploadStored)
  {
    return;
  }

  const uint32_t now = sys_now();
  if (((uint32_t)(now - s_lastAckMs) >= TFTP_LAST_ACK_WAIT_MS) || ((uint32_t)(now - s_storedMs) >= TFTP_LAST_ACK_MAX_MS))
  {
    IAP_tftp_finish();
  }
}

/**
  * @brief  Creates and initializes a UDP PCB for TFTP receive operation
  * @param  None
  * @retval None
  */
void IAP_tftpd_init(void)
{
  err_t err;
  unsigned port = 69; /* 69 is the port used for TFTP protocol initial transaction */

  /* create a new UDP PCB structure  */
  UDPpcb = udp_new();
  if (!UDPpcb)
  {
    /* Error creating PCB. Out of Memory  */
    return;
  }

  /* Bind this PCB to port 69  */
  err = udp_bind(UDPpcb, IP_ADDR_ANY, port);
  if (err == ERR_OK)
  {
    /* Initialize receive callback function  */
    udp_recv(UDPpcb, IAP_tftp_recv_callback, NULL);
  }
}

/************************ (C) COPYRIGHT STMicroelectronics *****END OF FILE****/
