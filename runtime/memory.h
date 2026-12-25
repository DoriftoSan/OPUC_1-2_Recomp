#pragma once
#include <cstdint>

constexpr uint32_t MEM1_SIZE = 0x01800000;  // 24 Mio
constexpr uint32_t MEM2_SIZE = 0x04000000;  // 64 Mio

extern uint8_t* g_base;

void mem_init();
bool mem_is_guest(const void* p);

inline uint32_t mem_r32(uint32_t a) { return __builtin_bswap32(*(uint32_t*)(g_base + a)); }
inline uint16_t mem_r16(uint32_t a) { return __builtin_bswap16(*(uint16_t*)(g_base + a)); }
inline void mem_w32(uint32_t a, uint32_t v) { *(uint32_t*)(g_base + a) = __builtin_bswap32(v); }
inline void mem_w16(uint32_t a, uint16_t v) { *(uint16_t*)(g_base + a) = __builtin_bswap16(v); }
inline char* mem_str(uint32_t a) { return (char*)(g_base + a); }
