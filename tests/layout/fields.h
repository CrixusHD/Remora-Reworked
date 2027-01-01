// Gibt Offset und Größe jedes Paketfelds aus. Die Namen WRITE (PC -> Board), DATA (Board -> PC) und MPG gelten für beide
// Seiten; die Typnamen sind gespiegelt: WRITE ist in der Firmware rxData_t, in der HAL-Komponente txData_t.
#include <stddef.h>
#include <stdio.h>

#define FIELD(msg, type, name) printf(#msg "." #name " %d %d\n", (int)offsetof(type, name), (int)sizeof(((type*)0)->name))
// das Byte-Feld der Union; seine Größe ist zum Teil die Sendelänge. Es heißt auf beiden Seiten verschieden.
#define BYTES(msg, type, name) printf(#msg "-Bytes %d %d\n", (int)offsetof(type, name), (int)sizeof(((type*)0)->name))
#define CONSTANT(name, value) printf("KONSTANTE." #name " %lld 0\n", (long long)(value))

#define PRINT_WRITE(T, bytes)																				\
	printf("WRITE 0 %d\n", (int)sizeof(T));																\
	BYTES(WRITE, T, bytes); FIELD(WRITE, T, header); FIELD(WRITE, T, jointFreqCmd); FIELD(WRITE, T, setPoint);					\
	FIELD(WRITE, T, jointEnable); FIELD(WRITE, T, outputs); FIELD(WRITE, T, seq);						\
	FIELD(WRITE, T, protoVersion); FIELD(WRITE, T, flags); FIELD(WRITE, T, bootId); FIELD(WRITE, T, releaseId);				\
	FIELD(WRITE, T, writeNo)

#define PRINT_DATA(T, bytes)																				\
	printf("DATA 0 %d\n", (int)sizeof(T));																\
	BYTES(DATA, T, bytes); FIELD(DATA, T, header); FIELD(DATA, T, jointFeedback); FIELD(DATA, T, processVariable);				\
	FIELD(DATA, T, inputs); FIELD(DATA, T, NVMPGinputs); FIELD(DATA, T, seq);						\
	FIELD(DATA, T, protoVersion); FIELD(DATA, T, bootId); FIELD(DATA, T, releaseId); FIELD(DATA, T, boardState);				\
	FIELD(DATA, T, lockReason); FIELD(DATA, T, lockModule); FIELD(DATA, T, resetCause); FIELD(DATA, T, lateFills)

#define PRINT_MPG(T, bytes)																				\
	printf("MPG 0 %d\n", (int)sizeof(T));																\
	BYTES(MPG, T, bytes); FIELD(MPG, T, header); FIELD(MPG, T, byte0); FIELD(MPG, T, byte1); FIELD(MPG, T, xPos);				\
	FIELD(MPG, T, yPos); FIELD(MPG, T, zPos); FIELD(MPG, T, aPos); FIELD(MPG, T, bPos);					\
	FIELD(MPG, T, cPos); FIELD(MPG, T, byte24); FIELD(MPG, T, reset); FIELD(MPG, T, byte26);			\
	FIELD(MPG, T, spindle_rpm); FIELD(MPG, T, spindle_on); FIELD(MPG, T, feed_rate_override);			\
	FIELD(MPG, T, slow_jog_rate); FIELD(MPG, T, spindle_rate_override); FIELD(MPG, T, spare35);			\
	FIELD(MPG, T, parameter_select); FIELD(MPG, T, axis_select); FIELD(MPG, T, mpg_multiplier);			\
	FIELD(MPG, T, spare39); FIELD(MPG, T, spare40); FIELD(MPG, T, spare41); FIELD(MPG, T, spare42);		\
	FIELD(MPG, T, spare43); FIELD(MPG, T, spare44); FIELD(MPG, T, spare45); FIELD(MPG, T, spare46);		\
	FIELD(MPG, T, spare47); FIELD(MPG, T, spare48); FIELD(MPG, T, spare49); FIELD(MPG, T, spare50)

#define PRINT_CONSTANTS()																				\
	CONSTANT(JOINTS, JOINTS); CONSTANT(VARIABLES, VARIABLES); CONSTANT(BUFFER_SIZE, BUFFER_SIZE);		\
	CONSTANT(PRU_DATA, PRU_DATA); CONSTANT(PRU_READ, PRU_READ); CONSTANT(PRU_WRITE, PRU_WRITE);			\
	CONSTANT(PRU_ACKNOWLEDGE, PRU_ACKNOWLEDGE); CONSTANT(PRU_ERR, PRU_ERR);								\
	CONSTANT(PRU_ESTOP, PRU_ESTOP); CONSTANT(SEQ_OFFSET_READ, SEQ_OFFSET_READ);							\
	CONSTANT(ACK_LEN, ACK_LEN); CONSTANT(PROTO_VERSION, PROTO_VERSION);				\
	CONSTANT(VERSION_OFFSET_READ, VERSION_OFFSET_READ); CONSTANT(WRITE_FLAG_ENABLE, WRITE_FLAG_ENABLE);	\
	CONSTANT(BOARD_INVALID, BOARD_INVALID); CONSTANT(BOARD_WAITING, BOARD_WAITING);						\
	CONSTANT(BOARD_READY, BOARD_READY); CONSTANT(BOARD_RELEASED, BOARD_RELEASED);						\
	CONSTANT(BOARD_LOCKED, BOARD_LOCKED)
