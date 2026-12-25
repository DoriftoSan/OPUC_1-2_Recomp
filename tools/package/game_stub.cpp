// Ajouté à game.dll (compilé sans bibliothèque C) : symbole exigé par l'ABI
// MSVC dès qu'un module manipule des flottants.
extern "C" int _fltused = 0;
