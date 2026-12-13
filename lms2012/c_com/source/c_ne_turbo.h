/*
 * c_ne_turbo.h - LEGO EV3 1.10NE Turbo USB Upload & Songs Management Protocol
 */
#ifndef C_NE_TURBO_H_
#define C_NE_TURBO_H_

#include "c_com.h"

/* 1.10NE Custom System Command opcodes */
#define NE_CMD_HELLO         0xB0
#define NE_CMD_TURBO_DEPLOY  0xB1
#define NE_CMD_TURBO_ACK     0xB2
#define NE_CMD_TURBO_DONE    0xB3
#define NE_CMD_LIST_SONGS    0xB4
#define NE_CMD_DELETE_SONG   0xB5

/* Flags for NE_CMD_TURBO_DEPLOY */
#define NE_FLAG_DEFLATE      0x01
#define NE_FLAG_BUNDLE       0x02

/* File entry mode flags inside bundle */
#define NE_FILE_CHMOD_X      0x01
#define NE_FILE_AUTO_RUN     0x02

/* Handle 0xB0..0xB5 commands from cComSystemCommand() */
void cNeHandleSystemCommand(UBYTE SysCmd, RXBUF *pRxBuf, TXBUF *pTxBuf);

/* Dispatch queued auto-run .rbf program once previous reply finishes */
void cNePollPendingRun(void);

#endif /* C_NE_TURBO_H_ */
