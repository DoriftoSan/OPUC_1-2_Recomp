// Espace d'adressage invité : 4 Gio réservés, MEM1/MEM2 mappés avec leurs
// miroirs non-cachés (0xC0000000 / 0xD0000000) et le cache verrouillé.
#include "memory.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>

uint8_t* g_base = nullptr;

typedef PVOID(WINAPI* PFN_VirtualAlloc2)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, void*, ULONG);
typedef PVOID(WINAPI* PFN_MapViewOfFile3)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG, void*, ULONG);

#ifndef MEM_RESERVE_PLACEHOLDER
#define MEM_RESERVE_PLACEHOLDER 0x00040000
#define MEM_REPLACE_PLACEHOLDER 0x00004000
#define MEM_PRESERVE_PLACEHOLDER 0x00000002
#endif

static PFN_VirtualAlloc2 pVirtualAlloc2;
static PFN_MapViewOfFile3 pMapViewOfFile3;

static void die(const char* what) {
    fprintf(stderr, "[mem] %s a échoué (err %lu)\n", what, GetLastError());
    exit(1);
}

static void split(uint32_t addr, uint32_t size) {
    if (!VirtualFree(g_base + addr, size, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) die("split placeholder");
}

static void map_section(HANDLE sec, uint32_t addr, uint32_t size) {
    split(addr, size);
    if (!pMapViewOfFile3(sec, GetCurrentProcess(), g_base + addr, 0, size, MEM_REPLACE_PLACEHOLDER,
                         PAGE_READWRITE, nullptr, 0))
        die("MapViewOfFile3");
}

void mem_init() {
    HMODULE kb = GetModuleHandleA("kernelbase.dll");
    pVirtualAlloc2 = (PFN_VirtualAlloc2)GetProcAddress(kb, "VirtualAlloc2");
    pMapViewOfFile3 = (PFN_MapViewOfFile3)GetProcAddress(kb, "MapViewOfFile3");
    if (!pVirtualAlloc2 || !pMapViewOfFile3) die("VirtualAlloc2/MapViewOfFile3 introuvables");

    const SIZE_T total = 0x100000000ull;
    g_base = (uint8_t*)pVirtualAlloc2(GetCurrentProcess(), nullptr, total, MEM_RESERVE | MEM_RESERVE_PLACEHOLDER,
                                      PAGE_NOACCESS, nullptr, 0);
    if (!g_base) die("réservation 4 Gio");

    HANDLE mem1 = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, MEM1_SIZE, nullptr);
    HANDLE mem2 = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, MEM2_SIZE, nullptr);
    if (!mem1 || !mem2) die("CreateFileMapping");

    map_section(mem1, 0x80000000u, MEM1_SIZE);
    map_section(mem1, 0xC0000000u, MEM1_SIZE);
    map_section(mem2, 0x90000000u, MEM2_SIZE);
    map_section(mem2, 0xD0000000u, MEM2_SIZE);

    // cache verrouillé (dcbz_l / DMA) : 16 Kio à 0xE0000000
    split(0xE0000000u, 0x10000);
    if (!pVirtualAlloc2(GetCurrentProcess(), g_base + 0xE0000000u, 0x10000,
                        MEM_RESERVE | MEM_COMMIT | MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0))
        die("locked cache");

    // Registres matériels (0xCC000000 Flipper, 0xCD000000/0xCD800000 Hollywood) :
    // mémoire factice pour que les accès directs non interceptés ne plantent pas.
    split(0xCC000000u, 0x02000000);
    if (!pVirtualAlloc2(GetCurrentProcess(), g_base + 0xCC000000u, 0x02000000,
                        MEM_RESERVE | MEM_COMMIT | MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0))
        die("MMIO factice");
}

bool mem_is_guest(const void* p) {
    return g_base && (const uint8_t*)p >= g_base && (const uint8_t*)p < g_base + 0x100000000ull;
}
