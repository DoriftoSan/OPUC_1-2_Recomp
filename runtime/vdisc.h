#pragma once
#include <cstdint>
#include <string>

bool vdisc_init(const std::string& root);
// Lecture dans la partition de données (offset en octets, non décalé)
// renvoie le chemin du premier fichier touché (nullptr si hors fichiers)
const char* vdisc_read(uint64_t off, uint32_t len, uint8_t* dst);
