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

#define IMAGE 7
#define VOLUME 8
#define OPTICAL 9
#define VOLUMES 10

typedef struct {
    ULONG mode,flags;
    WCHAR path[1024];
} SETTINGS;

extern SETTINGS Settings;
extern ULONG UnitCount;
NTSTATUS Configure(BOOLEAN disk);
NTSTATUS Mount(ULONG mode,ULONG gib,PWCHAR path);
void Unmount(void);
void ResetUnits(void);
BOOLEAN Storage(PORT *port,PUCHAR data);
#define SERIAL 12
#define NCM 15
NTSTATUS PortMode(ULONG mode);
NTSTATUS OpenTap(HANDLE *handle,PFILE_OBJECT *file);
