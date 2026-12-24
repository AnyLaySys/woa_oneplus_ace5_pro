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

extern WCHAR Manufacturer[64],Model[64],Product[128],DeviceSerial[33],Mac[13];
NTSTATUS Identity(void);

#define IMAGE 7
#define VOLUMES 8
#define OPTICAL 9

typedef struct {
    ULONG mode,flags;
    WCHAR path[1024];
} SETTINGS;

extern SETTINGS Settings;
extern ULONG UnitCount;
NTSTATUS Mount(ULONG mode,ULONG gib,PWCHAR path);
void Unmount(void);
void ResetUnits(void);
BOOLEAN Storage(PORT *port,PUCHAR data);
#define SERIAL 12
#define NCM 15
NTSTATUS ConfigurePorts(ULONG storage,ULONG serial,ULONG net);
NTSTATUS OpenTap(HANDLE *handle,PFILE_OBJECT *file);
