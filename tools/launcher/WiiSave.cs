// Sauvegarde Wii exportée sur carte SD (data.bin, menu Données de la Wii) -> dossier NAND du jeu.
//
// Format (le même que celui que lit Dolphin) :
//   0x0000  en-tête chiffré (0xF0C0 octets) : TitleID (8), taille de la bannière (4), droits,
//           MD5, puis la bannière (banner.bin du dossier de sauvegarde)
//   0xF0C0  en-tête « Bk » en clair (0x80) : nombre de fichiers en 0x0C
//   0xF140  pour chaque fichier ou dossier : en-tête 0x80 (magique 0x03ADF17E, taille, type 1 = fichier,
//           2 = dossier, nom en 0x0B, IV en 0x50), puis les données chiffrées, complétées à 64 octets
// Chiffrement AES-128-CBC avec la clé SD publique de la Wii (la même pour toutes les consoles).
using System;
using System.Collections.Generic;
using System.IO;
using System.Security.Cryptography;

class WiiSaveFile
{
    public string Name;   // chemin relatif au dossier data\ (séparateur /)
    public bool IsDir;
    public byte[] Data;
}

class WiiSave
{
    public uint TitleHigh, TitleLow;
    public byte[] Banner;
    public List<WiiSaveFile> Files = new List<WiiSaveFile>();

    public string TitleHex { get { return TitleLow.ToString("x8"); } }
    // code du jeu en lettres (ROUP, RIUP…)
    public string TitleCode
    {
        get
        {
            var c = new char[4];
            for (int i = 0; i < 4; i++)
            {
                int b = (int)(TitleLow >> (24 - 8 * i)) & 0xFF;
                c[i] = b >= 0x20 && b < 0x7F ? (char)b : '?';
            }
            return new string(c);
        }
    }

    static readonly byte[] SdKey = { 0xab, 0x01, 0xb9, 0xd8, 0xe1, 0x62, 0x2b, 0x08, 0xaf, 0xba, 0xd8, 0x4d, 0xbf, 0xc2, 0xa5, 0x5d };
    static readonly byte[] SdIv = { 0x21, 0x67, 0x12, 0xe6, 0xaa, 0x1f, 0x68, 0x9f, 0x95, 0xc5, 0xa2, 0x23, 0x24, 0xdc, 0x6a, 0x98 };
    const int HeaderSize = 0xF0C0, BkSize = 0x80, FileHeaderSize = 0x80;

    static byte[] Decrypt(byte[] src, int offset, int length, byte[] iv)
    {
        using (var aes = new RijndaelManaged { Mode = CipherMode.CBC, Padding = PaddingMode.None, KeySize = 128, BlockSize = 128, Key = SdKey, IV = iv })
        using (var d = aes.CreateDecryptor())
            return d.TransformFinalBlock(src, offset, length);
    }

    static uint U32(byte[] b, int o) { return (uint)(b[o] << 24 | b[o + 1] << 16 | b[o + 2] << 8 | b[o + 3]); }

    // Lit et déchiffre un data.bin ; InvalidDataException si ce n'en est pas un
    public static WiiSave Read(string path)
    {
        byte[] all = File.ReadAllBytes(path);
        if (all.Length < HeaderSize + BkSize) throw new InvalidDataException("data.bin trop court");
        var s = new WiiSave();
        byte[] hdr = Decrypt(all, 0, HeaderSize, SdIv);
        s.TitleHigh = U32(hdr, 0);
        s.TitleLow = U32(hdr, 4);
        uint bannerSize = U32(hdr, 8);
        if (s.TitleHigh != 0x00010000 || bannerSize > HeaderSize - 0x20) throw new InvalidDataException("en-tête invalide (fichier non chiffré avec la clé SD de la Wii)");
        s.Banner = new byte[bannerSize];
        Array.Copy(hdr, 0x20, s.Banner, 0, (int)bannerSize);

        int bk = HeaderSize;
        if (U32(all, bk + 4) != 0x426B0001) throw new InvalidDataException("bloc « Bk » absent");
        uint count = U32(all, bk + 0x0C);
        if (count > 1000) throw new InvalidDataException("nombre de fichiers invalide");
        int p = bk + BkSize;
        for (uint i = 0; i < count; i++)
        {
            if (p + FileHeaderSize > all.Length || U32(all, p) != 0x03ADF17E) throw new InvalidDataException("en-tête de fichier invalide");
            uint size = U32(all, p + 4);
            byte type = all[p + 0x0A];
            int n = 0;
            while (n < 0x45 && all[p + 0x0B + n] != 0) n++;
            string name = System.Text.Encoding.ASCII.GetString(all, p + 0x0B, n);
            var iv = new byte[16];
            Array.Copy(all, p + 0x50, iv, 0, 16);
            p += FileHeaderSize;
            CheckName(name);
            var f = new WiiSaveFile { Name = name, IsDir = type == 2 };
            if (type == 1)
            {
                int padded = (int)((size + 63) / 64 * 64);
                if (p + padded > all.Length) throw new InvalidDataException("fichier tronqué : " + name);
                byte[] plain = Decrypt(all, p, padded, iv);
                f.Data = new byte[size];
                Array.Copy(plain, f.Data, (int)size);
                p += padded;
            }
            else if (type != 2) throw new InvalidDataException("type d'entrée inconnu : " + type);
            s.Files.Add(f);
        }
        return s;
    }

    // noms venus du fichier : relatifs, sans « .. » ni caractère interdit
    static void CheckName(string name)
    {
        if (name.Length == 0 || name.StartsWith("/") || name.Contains("\\") || name.Contains(":"))
            throw new InvalidDataException("nom de fichier invalide : " + name);
        foreach (string part in name.Split('/'))
            if (part.Length == 0 || part == "." || part == ".." || part.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0)
                throw new InvalidDataException("nom de fichier invalide : " + name);
    }

    // Installe dans dataDir (dossier data\ du titre). L'ancien contenu, s'il y en a un, est déplacé
    // dans backupDir ; renvoie vrai dans ce cas.
    public bool Install(string dataDir, string backupDir)
    {
        bool backedUp = false;
        if (Directory.Exists(dataDir) && Directory.EnumerateFileSystemEntries(dataDir).GetEnumerator().MoveNext())
        {
            Directory.CreateDirectory(Path.GetDirectoryName(backupDir));
            Directory.Move(dataDir, backupDir);
            backedUp = true;
        }
        Directory.CreateDirectory(dataDir);
        File.WriteAllBytes(Path.Combine(dataDir, "banner.bin"), Banner);
        foreach (var f in Files)
        {
            string dst = Path.Combine(dataDir, f.Name.Replace('/', Path.DirectorySeparatorChar));
            if (f.IsDir) { Directory.CreateDirectory(dst); continue; }
            Directory.CreateDirectory(Path.GetDirectoryName(dst));
            File.WriteAllBytes(dst, f.Data);
        }
        return backedUp;
    }
}
