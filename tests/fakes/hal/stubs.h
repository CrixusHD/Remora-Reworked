// Eigene Mindest-Attrappen für LinuxCNC- und Socket-Funktionen. Damit lassen sich die HAL-Komponenten auch unter Windows
// und ohne LinuxCNC übersetzen, um ihre Paketstrukturen auszulesen. Ausgeführt wird davon nichts.
#pragma once
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>

typedef volatile bool	 hal_bit_t;
typedef volatile int32_t hal_s32_t;
typedef volatile uint32_t hal_u32_t;
typedef volatile double	 hal_float_t;
typedef enum { HAL_IN, HAL_OUT, HAL_IO } hal_pin_dir_t;
typedef enum { HAL_RO, HAL_RW } hal_param_dir_t;
typedef enum { RTAPI_MSG_ERR, RTAPI_MSG_INFO } msg_level_t;
#define HAL_NAME_LEN 47
#define MODULE_AUTHOR(s)
#define MODULE_DESCRIPTION(s)
#define MODULE_LICENSE(s)
#define RTAPI_MP_INT(v, d)
#define RTAPI_MP_STRING(v, d)
#define RTAPI_MP_ARRAY_STRING(v, n, d)

static int hal_init(const char* n) { return 1; }
static int hal_exit(int i) { return 0; }
static int hal_ready(int i) { return 0; }
static void* hal_malloc(long n) { return 0; }
static int hal_pin_bit_newf(hal_pin_dir_t d, hal_bit_t** p, int c, const char* f, ...) { return 0; }
static int hal_pin_float_newf(hal_pin_dir_t d, hal_float_t** p, int c, const char* f, ...) { return 0; }
static int hal_pin_s32_newf(hal_pin_dir_t d, hal_s32_t** p, int c, const char* f, ...) { return 0; }
static int hal_pin_u32_newf(hal_pin_dir_t d, hal_u32_t** p, int c, const char* f, ...) { return 0; }
static int hal_param_float_newf(hal_param_dir_t d, hal_float_t* p, int c, const char* f, ...) { return 0; }
static int hal_export_funct(const char* n, void (*f)(void*, long), void* a, int fp, int r, int c) { return 0; }
static long long rtapi_get_time(void) { return 0; }
static void rtapi_delay(long ns) {}
static void rtapi_print(const char* f, ...) {}
static void rtapi_print_msg(msg_level_t l, const char* f, ...) {}
static int rtapi_snprintf(char* b, unsigned long n, const char* f, ...) { return 0; }
int rtapi_app_main(void);
void rtapi_app_exit(void);

struct in_addr { uint32_t s_addr; };
struct sockaddr { uint16_t sa_family; char sa_data[14]; };
struct sockaddr_in { uint16_t sin_family; uint16_t sin_port; struct in_addr sin_addr; char sin_zero[8]; };
enum { AF_INET = 2, PF_INET = 2, SOCK_DGRAM = 2, IPPROTO_UDP = 17, SOL_SOCKET = 1, SO_RCVTIMEO, SO_SNDTIMEO, MSG_DONTWAIT = 64, INADDR_ANY = 0, SHUT_RDWR = 2 };
static uint16_t htons(uint16_t v) { return v; }
static uint32_t htonl(uint32_t v) { return v; }
static uint32_t inet_addr(const char* s) { return 0; }
static int socket(int a, int b, int c) { return -1; }
static int bind(int s, const struct sockaddr* a, int n) { return -1; }
static int connect(int s, const struct sockaddr* a, int n) { return -1; }
static int setsockopt(int s, int l, int o, const void* v, int n) { return -1; }
static int shutdown(int s, int how) { return -1; }
static int send(int s, const void* b, size_t n, int f) { return -1; }
static int recv(int s, void* b, size_t n, int f) { return -1; }
#ifdef _WIN32
#define bzero(p, n) memset((p), 0, (n))
#endif
