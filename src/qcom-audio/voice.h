#pragma once

#define SIA_VOICE_IOCTL 0x002260d0u
#define SIA_VOICE_ACTIVE 1u
#define SIA_VOICE_SPEAKER 2u
#define SIA_VOICE_MUTE 4u
#define SIA_VOICE_SIM2 8u

typedef struct {
    unsigned int Requested;
    unsigned int Applied;
    int Status;
} SIA_VOICE_STATE;

#define SIA_RECORD_CONTROL_IOCTL 0x002260d4u
#define SIA_RECORD_READ_IOCTL 0x002260d8u
#define SIA_RECORD_DIAGNOSTICS_IOCTL 0x002260e0u
#define SIA_RECORD_ABI 1u
#define SIA_RECORD_RATE 48000u
#define SIA_RECORD_BUFFER_BYTES 384000u

/* Read returns this header followed by interleaved signed 16-bit TX/RX PCM. */
typedef struct {
    unsigned int Version;
    unsigned int Active;
    int Status;
    unsigned int Bytes;
} SIA_RECORD_STATE;

/* Administrator-only command diagnostics. Cleanup must not hide the first
   failure in a recording attempt. This interface never sends DSP commands. */
typedef struct {
    unsigned int Version;
    unsigned int Command;
    unsigned int DspStatus;
    int Status;
    unsigned int FailureCommand;
    unsigned int FailureDspStatus;
    int FailureStatus;
} SIA_RECORD_DIAGNOSTICS;
