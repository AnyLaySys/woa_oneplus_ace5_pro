#pragma once
#include "../platform/gpi_transfer.h"
#include "identity.h"

typedef struct {
    GPI_SPI_RINGS *Rings;
    GPI_SPI_CONFIG Config;
    void *Context;
    GPI_SPI_WINDOW Window;
    NTSTATUS (*Finish)(void *context);
} JFP_GPI_SESSION;
