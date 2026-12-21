#pragma once
#include <ntifs.h>
#include <ntstrsafe.h>

#define MTP_CHUNK 65536
#define MTP_WINDOW (4*MTP_CHUNK)
#define MTP_TAG 'PtMA'
typedef struct _PORT PORT;
typedef struct _SESSION SESSION;

typedef enum {RxCommand,Rx,Tx,TxEnd} PHASE;
LONG Transfer(PORT *port, PUCHAR data, ULONG length, PHASE phase);
BOOLEAN Aborted(PORT *port);
SESSION *NewSession(PORT *port, PUCHAR buffer);
void FreeSession(SESSION *s);
ULONG Command(SESSION *s, ULONG length);
