#pragma once
#include <functional>

#include "ppc_context.h"

// Programme fn pour exécution en « contexte d'interruption » au prochain
// point où le code invité autorise les interruptions.
void events_post(std::function<void(PPCContext&)> fn);

// Lève l'interruption externe n (__OS_INTERRUPT_*) : son gestionnaire invité
// sera appelé au prochain point de livraison.
void events_raise_interrupt(uint32_t n);
