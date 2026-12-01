#pragma once

#define IPA_DMA_LEAF_TABLES 32u
#define IPA_DMA_TABLE_PAGES (5u + IPA_DMA_LEAF_TABLES)
typedef struct {
    uint64_t *tables;
    uint64_t physical;
    uint32_t count;
    uint32_t regions[IPA_DMA_LEAF_TABLES];
} IPA_DMA_MAP;

static int IpaDmaMapRange(IPA_DMA_MAP *map, uint64_t address, uint32_t bytes) {
    if (!map->tables || !map->physical || (map->physical & 4095u) || !bytes ||
        (address & 4095u) || (bytes & 4095u) || address < 4096u ||
        address >= 0x100000000ULL || bytes > 0x100000000ULL - address) return 0;
    for (uint64_t page = address; page < address + bytes; page += 4096u) {
        uint32_t region = (uint32_t)(page >> 21), index;
        for (index = 0; index < map->count; index++) if (map->regions[index] == region) break;
        if (index == map->count) {
            if (map->count == IPA_DMA_LEAF_TABLES) return 0;
            map->regions[map->count++] = region;
            uint32_t root = (uint32_t)(page >> 30);
            map->tables[root] = (map->physical + (1u + root) * 4096u) | 3u;
            map->tables[(1u + root) * 512u + ((page >> 21) & 511u)] =
                (map->physical + (5u + index) * 4096u) | 3u;
        }
        map->tables[(5u + index) * 512u + ((page >> 12) & 511u)] = page | 0xe43u;
    }
    return 1;
}

static int IpaDmaStateQuiescent(uint32_t state) {
    return state == 0u || state == 1u || state == 3u;
}
