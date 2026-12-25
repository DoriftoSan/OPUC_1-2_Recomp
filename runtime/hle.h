// Outils communs aux remplacements hôte (HLE) des fonctions du jeu / SDK.
#pragma once
#include <algorithm>
#include <cstdio>
#include <string>

#include "memory.h"
#include "ppc_context.h"
#include "ppc_funcs.h"

#define HLE(name) PPC_FUNC(ppc_##name)

// Appel d'une fonction invitée depuis l'hôte (adresse quelconque)
inline void guest_call(PPCContext& ctx, uint32_t addr) {
    uint8_t* base = g_base;
    PPC_CALL_INDIRECT(addr);
}

// printf invité : format à fmt, entiers à partir de r[gpr], flottants à partir de f[fpr]
std::string guest_format(PPCContext& ctx, uint32_t fmt, int gpr, int fpr = 1);
// idem avec une va_list invitée (vprintf)
std::string guest_vformat(PPCContext& ctx, uint32_t fmt, uint32_t va_list);

void dump_callstack();
const char* sym_name(uint32_t addr);

// Levée par OSLoadContext(contexte de la fibre courante) pendant la livraison
// d'une interruption : retour au point d'interruption (rattrapée par la pompe)
struct PPCContextReturn {};
bool events_delivering();

// Pompe d'événements : délivre les interruptions dues (alarmes, VI…)
void events_pump(PPCContext& ctx, bool idle);
