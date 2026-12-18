#pragma once
#define JFP_SE2_FRAME_DMA 1
#include "../platform/gpi_transfer.h"

DEFINE_GUID(GUID_JFP_SE2_SESSION, 0xc4b1f221, 0x9569, 0x4ab8, 0xa2, 0x7e, 0x10, 0x42, 0xd8, 0x55, 0x70, 0x45);
#define JFP_SE2_VERSION 1
#define JFP_SE2_ARENA_SIZE 94208u

typedef struct {
    ULONG Wrapper;
    ULONG Engine;
    ULONG BitsPerWord;
    GPI_SPI_CONFIG Config;
    GPI_SPI_WINDOW Window;
    PUCHAR Cpu;
    PHYSICAL_ADDRESS Dma;
    ULONG Length;
} JFP_SE2_RESOURCES;

typedef struct {
    INTERFACE Header;

    NTSTATUS (*Acquire)(PVOID provider, LARGE_INTEGER connection, ULONG arenaBytes,
                        PVOID *lease, JFP_SE2_RESOURCES *resources);

    NTSTATUS (*Start)(PVOID lease, const GPI_SPI_RINGS *rings);

    NTSTATUS (*Release)(PVOID lease);
} JFP_SE2_INTERFACE;
