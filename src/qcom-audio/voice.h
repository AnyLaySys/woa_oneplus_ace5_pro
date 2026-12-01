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
