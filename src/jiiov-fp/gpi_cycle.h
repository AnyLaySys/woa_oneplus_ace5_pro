#pragma once
typedef struct {
    ULONG Stage, Clock, Revision, Dma, Gsi, Before, Running, After;
    ULONG Stop, Released, Branch, Masks, Uncertain, Scratch, Pins;
} JFP_CYCLE;
