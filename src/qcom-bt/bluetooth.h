#pragma once
#include <ntifs.h>
#include <wdf.h>
#include <bthxddi.h>
#include "ibs.h"
#define QBT_TAG 'tBsA'
#define QBT_PACKET_MAX 4096u
#define QBT_RING_SIZE 65536u
#define QBT_RX_LIMIT 128u
#define QBT_FW_ROOT L"\\SystemRoot\\System32\\drivers\\wcn7861-bt\\"
typedef struct _QBT_PACKET { LIST_ENTRY Link; ULONG Length; UCHAR Data[1]; } QBT_PACKET;
typedef struct { ULONG Length; UCHAR Bytes[1]; } QBT_REQUEST;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(QBT_REQUEST, QbtRequest)
typedef struct _QBT {
 WDFINTERRUPT Interrupt;
 WDFDPC Dpc;
 WDFTIMER Boot;
 BOOLEAN ChildReady;
 WDFTIMER Timer;
 WDFSPINLOCK WorkLock;
 WDFQUEUE Writes, Reads[2];
 PUCHAR U, G, Wlan, Pins, Core, Cfg, Ch;
 ULONG AddedVotes, OldRoot[4], OldDfs, OldPins[4], OldUart[30];
 BOOLEAN Voted, RegistersSaved, ResetReleased;
 ULONGLONG BootDeadline;
 volatile LONG Online, Fault;
 BOOLEAN Paused, AckPending, TxDone;
 const UCHAR *TxBytes;
 BOOLEAN BootActive;
 KEVENT BootEvent;
 ULONG TxLength, TxAt;
 WDFREQUEST TxRequest, PendingWrite;
 QBT_IBS Ibs;
 UCHAR AckByte, ResetState;
 ULONGLONG TxDeadline;
 UCHAR Ring[QBT_RING_SIZE];
 ULONG RingRead, RingWrite;
 UCHAR Frame[QBT_PACKET_MAX+1];
 ULONG FrameHave, PacketCount;
 LIST_ENTRY Packets[2];
} QBT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(QBT, QbtDevice)
static __forceinline ULONG QbtRead(PUCHAR p, ULONG o) { return READ_REGISTER_ULONG((PULONG)(p+o)); }
static __forceinline VOID QbtWrite(PUCHAR p, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((PULONG)(p+o),v); KeMemoryBarrier(); }
NTSTATUS QbtMap(QBT*, WDFCMRESLIST);
VOID QbtUnmap(QBT*);
NTSTATUS QbtStart(QBT*);
VOID QbtStop(QBT*);
VOID QbtDelay(ULONG);
NTSTATUS QbtSend(QBT*, const UCHAR*, ULONG);
ULONG QbtTake(QBT*,UCHAR*,ULONG);
NTSTATUS QbtBootByte(QBT*, UCHAR*, ULONGLONG);
NTSTATUS QbtFastClock(QBT*);
NTSTATUS QbtHardwareStart(QBT*);
VOID QbtIrqOff(QBT*);
VOID QbtStartWire(QBT*,const UCHAR*,ULONG);
EVT_WDF_INTERRUPT_ISR QbtIsr;
