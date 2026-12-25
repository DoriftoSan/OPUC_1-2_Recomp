// Traductions du launcher et de « One Piece Unlimited Cruise.exe » (fr en de es it).
// La langue de l'interface suit la langue choisie pour le jeu (clé language= de opuc.ini).
// Clé = texte français ; les {0}, {1}… sont remplis par string.Format.
using System;
using System.Collections.Generic;
using System.IO;

static class Tr
{
    public static readonly string[] Codes = { "fr", "en", "de", "es", "it" };
    public static int Lang = 1;  // anglais par défaut

    public static void SetLanguage(string code)
    {
        int i = Array.IndexOf(Codes, code);
        Lang = i >= 0 ? i : 1;
    }

    // langue par défaut : celle de Windows si le jeu la propose, sinon anglais
    public static string DefaultCode()
    {
        string sys = System.Globalization.CultureInfo.CurrentUICulture.TwoLetterISOLanguageName;
        return Array.IndexOf(Codes, sys) >= 0 ? sys : "en";
    }

    // langue enregistrée dans opuc.ini (ou celle de Windows)
    public static string CodeFromIni(string iniPath)
    {
        try
        {
            if (File.Exists(iniPath))
                foreach (var l in File.ReadAllLines(iniPath))
                {
                    int eq = l.IndexOf('=');
                    if (eq > 0 && l.Substring(0, eq).Trim() == "language") return l.Substring(eq + 1).Trim();
                }
        }
        catch { }
        return DefaultCode();
    }

    public static string T(string fr, params object[] args)
    {
        string[] row;
        string s = Table.TryGetValue(fr, out row) ? row[Lang] : fr;
        return args.Length > 0 ? string.Format(s, args) : s;
    }

    static readonly Dictionary<string, string[]> Table = Build(new[] {
        // ---- launcher : fenêtre ----
        new[] { "aucun disque fourni : choisissez votre copie du jeu.", "no disc provided: choose your copy of the game.",
                "keine Disc angegeben: Wähle deine Kopie des Spiels.", "no se ha indicado ningún disco: elige tu copia del juego.",
                "nessun disco indicato: scegli la tua copia del gioco." },
        new[] { "Le Trésor sous les flots", "The Treasure Beneath the Waves", "Der Schatz unter den Wellen", "El tesoro bajo las olas", "Il tesoro sotto le onde" },
        new[] { "L'Éveil d'un héros", "Awakening of a Hero", "Das Erwachen eines Helden", "El despertar de un héroe", "Il risveglio di un eroe" },
        new[] { "{0} — portage PC", "{0} — PC port", "{0} — PC-Portierung", "{0} — versión para PC", "{0} — versione PC" },
        new[] { "Recompilation statique de la version Wii européenne ({0})", "Static recompilation of the European Wii version ({0})",
                "Statische Rekompilierung der europäischen Wii-Version ({0})", "Recompilación estática de la versión europea de Wii ({0})",
                "Ricompilazione statica della versione Wii europea ({0})" },
        new[] { "Recompilation statique des versions Wii européennes ({0})", "Static recompilation of the European Wii versions ({0})",
                "Statische Rekompilierung der europäischen Wii-Versionen ({0})", "Recompilación estática de las versiones europeas de Wii ({0})",
                "Ricompilazione statica delle versioni Wii europee ({0})" },
        new[] { "Installer un jeu depuis mon disque…", "Install a game from my disc…", "Ein Spiel von meiner Disc installieren…",
                "Instalar un juego desde mi disco…", "Installa un gioco dal mio disco…" },
        new[] { "Choisissez votre copie de l'un des deux jeux (.rvz, .iso, .wbfs…) : l'épisode est reconnu automatiquement.",
                "Choose your copy of either game (.rvz, .iso, .wbfs…): the episode is detected automatically.",
                "Wählen Sie Ihre Kopie eines der beiden Spiele (.rvz, .iso, .wbfs…): die Episode wird automatisch erkannt.",
                "Elija su copia de uno de los dos juegos (.rvz, .iso, .wbfs…): el episodio se detecta automáticamente.",
                "Scegli la tua copia di uno dei due giochi (.rvz, .iso, .wbfs…): l'episodio viene riconosciuto automaticamente." },
        new[] { "Mise à jour des icônes de manette…", "Updating controller icons…", "Controller-Symbole werden aktualisiert…",
                "Actualizando los iconos de mando…", "Aggiornamento delle icone del controller…" },
        new[] { "Icônes de manette à jour.", "Controller icons up to date.", "Controller-Symbole aktuell.", "Iconos de mando actualizados.", "Icone del controller aggiornate." },
        new[] { "Installation en cours…", "Installing…", "Installation läuft…", "Instalando…", "Installazione in corso…" },
        new[] { "Non installé", "Not installed", "Nicht installiert", "No instalado", "Non installato" },
        new[] { "Icônes de manette : pas encore disponibles pour cet épisode (boutons Wii affichés).",
                "Controller icons: not yet available for this episode (Wii buttons shown).",
                "Controller-Symbole: für diese Episode noch nicht verfügbar (Wii-Tasten werden angezeigt).",
                "Iconos de mando: aún no disponibles para este episodio (se muestran los botones de Wii).",
                "Icone del controller: non ancora disponibili per questo episodio (vengono mostrati i tasti Wii)." },
        new[] { "Installer depuis mon disque du jeu…", "Install from my game disc…", "Von meiner Spiel-Disc installieren…",
                "Instalar desde mi disco del juego…", "Installa dal mio disco di gioco…" },
        new[] { "Réinstaller depuis mon disque du jeu…", "Reinstall from my game disc…", "Von meiner Spiel-Disc neu installieren…",
                "Reinstalar desde mi disco del juego…", "Reinstalla dal mio disco di gioco…" },
        new[] { "Jouer", "Play", "Spielen", "Jugar", "Gioca" },
        new[] { "Raccourci sur le bureau", "Desktop shortcut", "Desktop-Verknüpfung", "Acceso directo en el escritorio", "Collegamento sul desktop" },
        new[] { "Installer…", "Install…", "Installieren…", "Instalar…", "Installa…" },
        new[] { "Réinstaller…", "Reinstall…", "Neu installieren…", "Reinstalar…", "Reinstalla…" },
        new[] { "Mettre à jour et jouer", "Update and play", "Aktualisieren und spielen", "Actualizar y jugar", "Aggiorna e gioca" },
        new[] { "Une mise à jour du jeu est nécessaire avant de jouer.\n\nLe launcher va la faire (quelques minutes, sans votre disque ni toucher à vos sauvegardes), puis le jeu démarrera.",
                "A game update is required before playing.\n\nThe launcher will do it (a few minutes, no disc needed, your saves are not touched), then the game will start.",
                "Vor dem Spielen ist ein Update des Spiels nötig.\n\nDer Launcher führt es durch (einige Minuten, ohne Disc, deine Spielstände bleiben unberührt), danach startet das Spiel.",
                "Es necesaria una actualización del juego antes de jugar.\n\nEl launcher la hará (unos minutos, sin el disco y sin tocar tus partidas guardadas) y después se iniciará el juego.",
                "È necessario un aggiornamento del gioco prima di giocare.\n\nIl launcher lo eseguirà (qualche minuto, senza disco e senza toccare i tuoi salvataggi), poi il gioco si avvierà." },
        new[] { "⬆ Mise à jour disponible", "⬆ Update available", "⬆ Update verfügbar", "⬆ Actualización disponible", "⬆ Aggiornamento disponibile" },
        new[] { "Mise à jour en cours…", "Updating…", "Aktualisierung läuft…", "Actualizando…", "Aggiornamento in corso…" },
        new[] { "Mise à jour terminée.", "Update complete.", "Aktualisierung abgeschlossen.", "Actualización completada.", "Aggiornamento completato." },
        new[] { "Mise à jour interrompue.", "Update interrupted.", "Aktualisierung abgebrochen.", "Actualización interrumpida.", "Aggiornamento interrotto." },
        new[] { "Mise à jour de {0} vers la version {1}…", "Updating {0} to version {1}…", "{0} wird auf Version {1} aktualisiert…",
                "Actualizando {0} a la versión {1}…", "Aggiornamento di {0} alla versione {1}…" },
        new[] { "✔ Mise à jour terminée en {0:0} min {1:00} s.", "✔ Update completed in {0:0} min {1:00} s.", "✔ Aktualisierung in {0:0} Min. {1:00} s abgeschlossen.",
                "✔ Actualización completada en {0:0} min {1:00} s.", "✔ Aggiornamento completato in {0:0} min {1:00} s." },
        new[] { "Créer le raccourci", "Create shortcut", "Verknüpfung erstellen", "Crear acceso directo", "Crea collegamento" },
        new[] { "Plein écran", "Fullscreen", "Vollbild", "Pantalla completa", "Schermo intero" },
        new[] { "Couper le son", "Mute", "Stummschalten", "Silenciar", "Disattiva audio" },
        new[] { "Afficher la console (diagnostic)", "Show console (diagnostics)", "Konsole anzeigen (Diagnose)",
                "Mostrar la consola (diagnóstico)", "Mostra la console (diagnostica)" },
        new[] { "Options en jeu : touche F10, ou appuyer sur les deux sticks de la manette en même temps.",
                "In-game options: F10 key, or press both controller sticks at the same time.",
                "Optionen im Spiel: Taste F10 oder beide Sticks des Controllers gleichzeitig drücken.",
                "Opciones en el juego: tecla F10, o pulsa los dos sticks del mando a la vez.",
                "Opzioni in gioco: tasto F10, oppure premi insieme le due levette del controller." },
        new[] { "Langue du jeu :", "Game language:", "Spielsprache:", "Idioma del juego:", "Lingua del gioco:" },
        new[] { "L'installation est en cours, merci de patienter.", "Installation in progress, please wait.",
                "Die Installation läuft, bitte warten.", "La instalación está en curso, espera por favor.", "Installazione in corso, attendere." },
        new[] { "Dossier : {0}", "Folder: {0}", "Ordner: {0}", "Carpeta: {0}", "Cartella: {0}" },
        new[] { "⚠ Paquet incomplet : dossier toolchain introuvable.", "⚠ Incomplete package: toolchain folder not found.",
                "⚠ Unvollständiges Paket: Ordner toolchain nicht gefunden.", "⚠ Paquete incompleto: no se encuentra la carpeta toolchain.",
                "⚠ Pacchetto incompleto: cartella toolchain non trovata." },
        new[] { "✔ Jeu installé, prêt à jouer.", "✔ Game installed, ready to play.", "✔ Spiel installiert, bereit zum Spielen.",
                "✔ Juego instalado, listo para jugar.", "✔ Gioco installato, pronto per giocare." },
        new[] { "Jeu non installé : choisissez votre copie du disque (.rvz, .iso, .wbfs…).",
                "Game not installed: choose your copy of the disc (.rvz, .iso, .wbfs…).",
                "Spiel nicht installiert: Wähle deine Kopie der Disc (.rvz, .iso, .wbfs…).",
                "Juego no instalado: elige tu copia del disco (.rvz, .iso, .wbfs…).",
                "Gioco non installato: scegli la tua copia del disco (.rvz, .iso, .wbfs…)." },
        new[] { "Jeu lancé.", "Game started.", "Spiel gestartet.", "Juego iniciado.", "Gioco avviato." },
        new[] { "Impossible de lancer le jeu : {0}", "Unable to start the game: {0}", "Das Spiel kann nicht gestartet werden: {0}",
                "No se puede iniciar el juego: {0}", "Impossibile avviare il gioco: {0}" },
        new[] { "Raccourci créé sur le bureau : {0}", "Desktop shortcut created: {0}", "Desktop-Verknüpfung erstellt: {0}",
                "Acceso directo creado en el escritorio: {0}", "Collegamento creato sul desktop: {0}" },
        new[] { "Impossible de créer le raccourci : {0}", "Unable to create the shortcut: {0}", "Die Verknüpfung kann nicht erstellt werden: {0}",
                "No se puede crear el acceso directo: {0}", "Impossibile creare il collegamento: {0}" },
        // ---- launcher : import d'une sauvegarde Wii (data.bin) ----
        new[] { "Importer une sauvegarde Wii…", "Import a Wii save…", "Wii-Spielstand importieren…", "Importar una partida de Wii…", "Importa un salvataggio Wii…" },
        new[] { "Sauvegarde Wii copiée sur carte SD (data.bin)", "Wii save copied to an SD card (data.bin)", "Auf SD-Karte kopierter Wii-Spielstand (data.bin)",
                "Partida de Wii copiada en una tarjeta SD (data.bin)", "Salvataggio Wii copiato su scheda SD (data.bin)" },
        new[] { "Sauvegarde Wii", "Wii save", "Wii-Spielstand", "Partida de Wii", "Salvataggio Wii" },
        new[] { "Ce fichier n'est pas une sauvegarde Wii lisible.\n\n{0}", "This file is not a readable Wii save.\n\n{0}",
                "Diese Datei ist kein lesbarer Wii-Spielstand.\n\n{0}", "Este archivo no es una partida de Wii legible.\n\n{0}",
                "Questo file non è un salvataggio Wii leggibile.\n\n{0}" },
        new[] { "Cette sauvegarde appartient à un autre jeu (code {0}), pas à One Piece Unlimited Cruise 1 ou 2 en version européenne.",
                "This save belongs to another game (code {0}), not to the European version of One Piece Unlimited Cruise 1 or 2.",
                "Dieser Spielstand gehört zu einem anderen Spiel (Code {0}), nicht zur europäischen Version von One Piece Unlimited Cruise 1 oder 2.",
                "Esta partida pertenece a otro juego (código {0}), no a la versión europea de One Piece Unlimited Cruise 1 o 2.",
                "Questo salvataggio appartiene a un altro gioco (codice {0}), non alla versione europea di One Piece Unlimited Cruise 1 o 2." },
        new[] { "{0} est lancé : quittez le jeu avant d'importer une sauvegarde.", "{0} is running: quit the game before importing a save.",
                "{0} läuft: Beende das Spiel, bevor du einen Spielstand importierst.", "{0} está en ejecución: cierra el juego antes de importar una partida.",
                "{0} è in esecuzione: chiudi il gioco prima di importare un salvataggio." },
        new[] { "Importer cette sauvegarde de {0} ?", "Import this {0} save?", "Diesen Spielstand von {0} importieren?",
                "¿Importar esta partida de {0}?", "Importare questo salvataggio di {0}?" },
        new[] { "La sauvegarde actuelle ne sera pas effacée : elle sera déplacée dans {0}.", "The current save will not be erased: it will be moved to {0}.",
                "Der aktuelle Spielstand wird nicht gelöscht, sondern nach {0} verschoben.", "La partida actual no se borrará: se moverá a {0}.",
                "Il salvataggio attuale non verrà cancellato: sarà spostato in {0}." },
        new[] { "Sauvegarde Wii importée pour {0} ({1} fichiers).", "Wii save imported for {0} ({1} files).", "Wii-Spielstand für {0} importiert ({1} Dateien).",
                "Partida de Wii importada para {0} ({1} archivos).", "Salvataggio Wii importato per {0} ({1} file)." },
        new[] { "Ancienne sauvegarde conservée dans {0}", "Previous save kept in {0}", "Vorheriger Spielstand aufbewahrt in {0}",
                "Partida anterior guardada en {0}", "Salvataggio precedente conservato in {0}" },
        new[] { "Sauvegarde importée. Elle sera chargée au prochain lancement de {0}.", "Save imported. It will be loaded the next time you start {0}.",
                "Spielstand importiert. Er wird beim nächsten Start von {0} geladen.", "Partida importada. Se cargará la próxima vez que inicies {0}.",
                "Salvataggio importato. Verrà caricato al prossimo avvio di {0}." },
        new[] { "Impossible d'importer la sauvegarde : {0}", "Unable to import the save: {0}", "Der Spielstand kann nicht importiert werden: {0}",
                "No se puede importar la partida: {0}", "Impossibile importare il salvataggio: {0}" },
        // ---- launcher : installation ----
        new[] { "Votre copie de {0} (Wii, Europe)", "Your copy of {0} (Wii, Europe)", "Deine Kopie von {0} (Wii, Europa)",
                "Tu copia de {0} (Wii, Europa)", "La tua copia di {0} (Wii, Europa)" },
        new[] { "Images de disque Wii", "Wii disc images", "Wii-Disc-Images", "Imágenes de disco de Wii", "Immagini disco Wii" },
        new[] { "Tous les fichiers", "All files", "Alle Dateien", "Todos los archivos", "Tutti i file" },
        new[] { "Il faut environ {0} Go libres sur {1} (le jeu extrait occupe 3,7 Go).",
                "About {0} GB of free space is needed on {1} (the extracted game takes 3.7 GB).",
                "Auf {1} werden etwa {0} GB freier Speicher benötigt (das entpackte Spiel belegt 3,7 GB).",
                "Se necesitan unos {0} GB libres en {1} (el juego extraído ocupa 3,7 GB).",
                "Servono circa {0} GB liberi su {1} (il gioco estratto occupa 3,7 GB)." },
        new[] { "✖ Échec : {0}", "✖ Failed: {0}", "✖ Fehler: {0}", "✖ Error: {0}", "✖ Errore: {0}" },
        new[] { "Installation terminée.", "Installation complete.", "Installation abgeschlossen.", "Instalación completada.", "Installazione completata." },
        new[] { "Installation interrompue.", "Installation stopped.", "Installation abgebrochen.", "Instalación interrumpida.", "Installazione interrotta." },
        new[] { "Installation terminée !\n\nCréer un raccourci « {0} » sur le bureau pour lancer le jeu directement ?",
                "Installation complete!\n\nCreate a \"{0}\" shortcut on the desktop to start the game directly?",
                "Installation abgeschlossen!\n\nEine Verknüpfung „{0}“ auf dem Desktop erstellen, um das Spiel direkt zu starten?",
                "¡Instalación completada!\n\n¿Crear un acceso directo «{0}» en el escritorio para iniciar el juego directamente?",
                "Installazione completata!\n\nCreare un collegamento «{0}» sul desktop per avviare direttamente il gioco?" },
        new[] { "L'installation a échoué. Le détail est dans la fenêtre et dans logs\\installation.log.",
                "The installation failed. Details are in the window and in logs\\installation.log.",
                "Die Installation ist fehlgeschlagen. Details stehen im Fenster und in logs\\installation.log.",
                "La instalación ha fallado. Los detalles están en la ventana y en logs\\installation.log.",
                "L'installazione non è riuscita. I dettagli sono nella finestra e in logs\\installation.log." },
        new[] { "1/5 — Identification du disque…", "1/5 — Identifying the disc…", "1/5 — Disc wird erkannt…",
                "1/5 — Identificando el disco…", "1/5 — Identificazione del disco…" },
        new[] { "Disque : {0}", "Disc: {0}", "Disc: {0}", "Disco: {0}", "Disco: {0}" },
        new[] { "ce fichier n'est pas une image de disque reconnue.", "this file is not a recognized disc image.",
                "diese Datei ist kein erkanntes Disc-Image.", "este archivo no es una imagen de disco reconocida.",
                "questo file non è un'immagine disco riconosciuta." },
        new[] { "ce disque est {0}, or ce portage attend la version européenne {1}.",
                "this disc is {0}, but this port requires the European version {1}.",
                "diese Disc ist {0}, diese Portierung benötigt aber die europäische Version {1}.",
                "este disco es {0}, pero esta versión requiere la versión europea {1}.",
                "questo disco è {0}, ma questa versione richiede la versione europea {1}." },
        new[] { "Disque reconnu : {0}.", "Disc recognized: {0}.", "Disc erkannt: {0}.", "Disco reconocido: {0}.", "Disco riconosciuto: {0}." },
        new[] { "2/5 — Extraction du disque (3,7 Go, quelques minutes)…", "2/5 — Extracting the disc (3.7 GB, a few minutes)…",
                "2/5 — Disc wird entpackt (3,7 GB, einige Minuten)…", "2/5 — Extrayendo el disco (3,7 GB, unos minutos)…",
                "2/5 — Estrazione del disco (3,7 GB, alcuni minuti)…" },
        new[] { "extraction incomplète (sys\\main.dol absent).", "incomplete extraction (sys\\main.dol missing).",
                "Entpacken unvollständig (sys\\main.dol fehlt).", "extracción incompleta (falta sys\\main.dol).",
                "estrazione incompleta (sys\\main.dol mancante)." },
        new[] { "3/5 — Vérification de l'exécutable du jeu…", "3/5 — Checking the game executable…", "3/5 — Spielprogramm wird überprüft…",
                "3/5 — Comprobando el ejecutable del juego…", "3/5 — Verifica dell'eseguibile del gioco…" },
        new[] { "main.dol ne correspond pas à la version attendue (SHA-1 {0}).", "main.dol does not match the expected version (SHA-1 {0}).",
                "main.dol entspricht nicht der erwarteten Version (SHA-1 {0}).", "main.dol no corresponde a la versión esperada (SHA-1 {0}).",
                "main.dol non corrisponde alla versione prevista (SHA-1 {0})." },
        new[] { "main.dol vérifié (SHA-1 {0}).", "main.dol verified (SHA-1 {0}).", "main.dol überprüft (SHA-1 {0}).",
                "main.dol verificado (SHA-1 {0}).", "main.dol verificato (SHA-1 {0})." },
        new[] { "4/5 — Recompilation du code PowerPC en C++…", "4/5 — Recompiling the PowerPC code to C++…",
                "4/5 — PowerPC-Code wird nach C++ rekompiliert…", "4/5 — Recompilando el código PowerPC a C++…",
                "4/5 — Ricompilazione del codice PowerPC in C++…" },
        new[] { "5/5 — Compilation ({0} fichiers)…", "5/5 — Compiling ({0} files)…", "5/5 — Kompilierung ({0} Dateien)…",
                "5/5 — Compilando ({0} archivos)…", "5/5 — Compilazione ({0} file)…" },
        new[] { "5/5 — Compilation : {0} / {1} fichiers…", "5/5 — Compiling: {0} / {1} files…", "5/5 — Kompilierung: {0} / {1} Dateien…",
                "5/5 — Compilando: {0} / {1} archivos…", "5/5 — Compilazione: {0} / {1} file…" },
        new[] { "la compilation a échoué.", "compilation failed.", "die Kompilierung ist fehlgeschlagen.", "la compilación ha fallado.",
                "la compilazione non è riuscita." },
        new[] { "5/5 — Édition des liens de game.dll…", "5/5 — Linking game.dll…", "5/5 — game.dll wird gelinkt…",
                "5/5 — Enlazando game.dll…", "5/5 — Collegamento di game.dll…" },
        new[] { "Icônes de manette (Xbox, PlayStation, Switch) à la place des boutons Wii…", "Controller icons (Xbox, PlayStation, Switch) in place of the Wii buttons…",
                "Controller-Symbole (Xbox, PlayStation, Switch) anstelle der Wii-Tasten…", "Iconos de mando (Xbox, PlayStation, Switch) en lugar de los botones de Wii…",
                "Icone del controller (Xbox, PlayStation, Switch) al posto dei tasti Wii…" },
        new[] { "⚠ Icônes de manette non générées : {0}", "⚠ Controller icons not generated: {0}", "⚠ Controller-Symbole nicht erzeugt: {0}",
                "⚠ Iconos de mando no generados: {0}", "⚠ Icone del controller non generate: {0}" },
        new[] { "Nettoyage des fichiers intermédiaires…", "Cleaning up intermediate files…", "Zwischendateien werden entfernt…",
                "Limpiando archivos intermedios…", "Pulizia dei file intermedi…" },
        new[] { "✔ Installation terminée en {0:0} min {1:00} s.", "✔ Installation completed in {0:0} min {1:00} s.",
                "✔ Installation abgeschlossen in {0:0} min {1:00} s.", "✔ Instalación completada en {0:0} min {1:00} s.",
                "✔ Installazione completata in {0:0} min {1:00} s." },
        new[] { "{0} a échoué (code {1}).", "{0} failed (code {1}).", "{0} ist fehlgeschlagen (Code {1}).", "{0} ha fallado (código {1}).",
                "{0} non è riuscito (codice {1})." },
        // ---- lancement direct du jeu ----
        new[] { "Le jeu n'est pas encore installé.\n\nOuvrir le launcher pour l'installer depuis votre disque du jeu ?",
                "The game is not installed yet.\n\nOpen the launcher to install it from your game disc?",
                "Das Spiel ist noch nicht installiert.\n\nDen Launcher öffnen, um es von deiner Spiel-Disc zu installieren?",
                "El juego aún no está instalado.\n\n¿Abrir el launcher para instalarlo desde tu disco del juego?",
                "Il gioco non è ancora installato.\n\nAprire il launcher per installarlo dal tuo disco di gioco?" },
        new[] { "Le jeu est déjà lancé.", "The game is already running.", "Das Spiel läuft bereits.", "El juego ya se está ejecutando.",
                "Il gioco è già in esecuzione." },
        new[] { "Le jeu s'est arrêté avec le code {0}.\n\nDétails : logs\\{1}.log", "The game stopped with code {0}.\n\nDetails: logs\\{1}.log",
                "Das Spiel wurde mit Code {0} beendet.\n\nDetails: logs\\{1}.log", "El juego se detuvo con el código {0}.\n\nDetalles: logs\\{1}.log",
                "Il gioco si è arrestato con il codice {0}.\n\nDettagli: logs\\{1}.log" },
        new[] { "Le jeu a planté (code {0}).\n\nUn rapport a été enregistré dans logs\\plantages :\n{1}\n\nJoignez ce(s) fichier(s) à votre signalement. Ouvrir le dossier ?",
                "The game crashed (code {0}).\n\nA report was saved in logs\\plantages:\n{1}\n\nPlease attach the file(s) to your report. Open the folder?",
                "Das Spiel ist abgestürzt (Code {0}).\n\nEin Bericht wurde in logs\\plantages gespeichert:\n{1}\n\nBitte füge die Datei(en) deiner Meldung bei. Ordner öffnen?",
                "El juego se ha bloqueado (código {0}).\n\nSe ha guardado un informe en logs\\plantages:\n{1}\n\nAdjunta el/los archivo(s) a tu informe. ¿Abrir la carpeta?",
                "Il gioco si è bloccato (codice {0}).\n\nUn rapporto è stato salvato in logs\\plantages:\n{1}\n\nAllega il/i file alla tua segnalazione. Aprire la cartella?" },
    });

    static Dictionary<string, string[]> Build(string[][] rows)
    {
        var d = new Dictionary<string, string[]>();
        foreach (var r in rows) d[r[0]] = r;
        return d;
    }
}
