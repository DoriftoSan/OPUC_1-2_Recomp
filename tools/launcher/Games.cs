// Les deux épisodes gérés par le launcher et leur dossier d'installation.
//
// Disposition du dossier du paquet :
//   runtime\            opuc.exe et ses DLL, communs aux deux jeux (sans game.dll)
//   ROUPAF\, RIUPAF\    un dossier par jeu installé :
//       game.dll        code du jeu recompilé depuis le disque de l'utilisateur
//       jeu\            disque extrait
//       textures\       icônes de manette : xbox, playstation, switch (textures de remplacement)
//       nand\           sauvegardes
//   opuc.ini            réglages partagés (variable OPUC_INI pour le jeu)
//
// Le jeu est lancé avec le dossier de l'épisode comme dossier courant (nand\, textures\)
// et dans le PATH : opuc.exe y trouve game.dll, absent de runtime\.
using System;
using System.IO;
using System.Linq;
using System.Security.Cryptography;

class GameInfo
{
    public string Id, Title, Exe;
    public string Dir(string root) { return Path.Combine(root, Id); }
    public bool Installed(string root)
    {
        return File.Exists(Path.Combine(Dir(root), "game.dll")) && File.Exists(Path.Combine(Dir(root), "jeu", "sys", "main.dol"));
    }
    // disque entièrement extrait : marque posée après l'extraction (installations plus anciennes : game.dll présent)
    public string ExtractedMark(string root) { return Path.Combine(Dir(root), "jeu.complet"); }
    public bool Extracted(string root)
    {
        return File.Exists(Path.Combine(Dir(root), "jeu", "sys", "main.dol")) && (File.Exists(ExtractedMark(root)) || Installed(root));
    }
    // empreinte du paquet qui a servi à construire game.dll
    public string StampPath(string root) { return Path.Combine(Dir(root), "build.version"); }

    // Mise à jour nécessaire : le paquet a changé depuis la construction de game.dll (ou reconstruction
    // interrompue), disque encore extrait -> game.dll à reconstruire, sans le disque.
    // expected : empreinte déjà calculée (Games.BuildVersion), null pour la calculer ici.
    public bool NeedsUpdate(string root, string expected = null)
    {
        try
        {
            if (!Extracted(root) || !File.Exists(Path.Combine(root, "sdk", "recomp", "recomp.py"))) return false;
            if (!Installed(root) || !File.Exists(StampPath(root))) return true;
            return File.ReadAllText(StampPath(root)).Trim() != (expected ?? Games.BuildVersion(root, this));
        }
        catch { return false; }
    }

    // TitleID Wii (partie basse) : 4 premiers caractères du Game ID, en hexadécimal (ROUP -> 524f5550)
    public string TitleHex
    {
        get
        {
            var s = new System.Text.StringBuilder();
            foreach (char c in Id.Substring(0, 4)) s.Append(((int)c).ToString("x2"));
            return s.ToString();
        }
    }
    // dossier de sauvegarde du jeu dans son NAND
    public string SaveDir(string root) { return Path.Combine(Dir(root), "nand", "title", "00010000", TitleHex, "data"); }
    // verrou tenu par « One Piece Unlimited Cruise N.exe » tant que le jeu tourne
    public string MutexName(string root) { return "OPUC-" + Dir(root).ToLowerInvariant().GetHashCode().ToString("X8"); }
    public bool Running(string root)
    {
        System.Threading.Mutex m;
        if (!System.Threading.Mutex.TryOpenExisting(MutexName(root), out m)) return false;
        m.Dispose();
        return true;
    }
}

static class Games
{
    public static readonly GameInfo[] All = {
        new GameInfo { Id = "ROUPAF", Title = "One Piece Unlimited Cruise 1", Exe = "One Piece Unlimited Cruise 1.exe" },
        new GameInfo { Id = "RIUPAF", Title = "One Piece Unlimited Cruise 2", Exe = "One Piece Unlimited Cruise 2.exe" },
    };

    public static GameInfo ById(string id) { return All.FirstOrDefault(g => g.Id == id); }

    // empreinte de tout ce qui sert à produire game.dll (recompilateur, configuration, en-têtes, bibliothèques)
    public static string BuildVersion(string root, GameInfo g)
    {
        Func<string[], string> P = parts => Path.Combine(new[] { root }.Concat(parts).ToArray());
        var files = new System.Collections.Generic.List<string> { P(new[] { "sdk", "recomp", "recomp.py" }), P(new[] { "sdk", "src", "game_stub.cpp" }) };
        foreach (var d in new[] { P(new[] { "sdk", "config", g.Id }), P(new[] { "sdk", "include" }), P(new[] { "sdk", "lib" }) })
            if (Directory.Exists(d)) files.AddRange(Directory.GetFiles(d, "*", SearchOption.AllDirectories).OrderBy(f => f, StringComparer.Ordinal));
        using (var sha = SHA1.Create())
        {
            foreach (var f in files.Where(File.Exists))
            {
                var b = File.ReadAllBytes(f);
                sha.TransformBlock(b, 0, b.Length, null, 0);
            }
            sha.TransformFinalBlock(new byte[0], 0, 0);
            return string.Concat(sha.Hash.Select(b => b.ToString("x2")));
        }
    }

    // Ancienne disposition (UC1 seul) : runtime\game.dll, jeu\ROUPAF, textures\, nand\ à la racine.
    // Renvoie vrai si quelque chose a été déplacé.
    public static bool MigrateOld(string root)
    {
        bool moved = false;
        string oldDll = Path.Combine(root, "runtime", "game.dll");
        string uc1 = All[0].Dir(root);
        try
        {
            if (File.Exists(oldDll))
            {
                Directory.CreateDirectory(uc1);
                string dll = Path.Combine(uc1, "game.dll");
                if (File.Exists(dll)) File.Delete(oldDll); else File.Move(oldDll, dll);
                moved = true;
            }
            string oldGame = Path.Combine(root, "jeu", All[0].Id);
            if (Directory.Exists(oldGame) && !Directory.Exists(Path.Combine(uc1, "jeu")))
            {
                Directory.CreateDirectory(uc1);
                Directory.Move(oldGame, Path.Combine(uc1, "jeu"));
                try { Directory.Delete(Path.Combine(root, "jeu")); } catch { }  // seulement s'il est vide
                moved = true;
            }
            if (moved)
                foreach (string d in new[] { "textures", "nand" })
                    if (Directory.Exists(Path.Combine(root, d)) && !Directory.Exists(Path.Combine(uc1, d)))
                        Directory.Move(Path.Combine(root, d), Path.Combine(uc1, d));
            string oldExe = Path.Combine(root, "One Piece Unlimited Cruise.exe");
            if (File.Exists(oldExe)) { File.Delete(oldExe); moved = true; }
        }
        catch { }
        return moved;
    }
}
