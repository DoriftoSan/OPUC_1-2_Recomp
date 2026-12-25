// « One Piece Unlimited Cruise 1.exe » / « … 2.exe » : lance directement un épisode installé
// par le launcher (compilé deux fois, /define:UC1 ou /define:UC2).
//
// - jeu installé : démarre runtime\opuc.exe sur <ID>\jeu, dossier courant <ID>\, sans fenêtre
//   de console (sortie dans logs\<ID>.log, sauf si « console=1 » dans opuc.ini) ;
// - jeu non installé : propose d'ouvrir « OPUC Launcher.exe » pour l'installer ;
// - jeu construit avec un ancien paquet (Games.NeedsUpdate) : mise à jour obligatoire, faite par
//   « OPUC Launcher.exe --update <ID> », qui relance ensuite le jeu.
//
// Compilé avec le csc du .NET Framework 4 intégré à Windows (C# 5).
using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace OpucPlay
{
    static class Program
    {
#if UC2
        static readonly GameInfo Game = Games.All[1];
#else
        static readonly GameInfo Game = Games.All[0];
#endif
        static readonly string Title = Game.Title;
        static readonly string root = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
        static string P(params string[] parts) { return Path.Combine(new[] { root }.Concat(parts).ToArray()); }

        [STAThread]
        static int Main()
        {
            Application.EnableVisualStyles();
            Tr.SetLanguage(Tr.CodeFromIni(P("opuc.ini")));  // messages dans la langue choisie pour le jeu
            string exe = P("runtime", "opuc.exe");
            Games.MigrateOld(root);  // ancienne disposition (UC1 seul)
            if (Game.NeedsUpdate(root))
            {
                string launcher = P("OPUC Launcher.exe");
                var r = MessageBox.Show(Tr.T("Une mise à jour du jeu est nécessaire avant de jouer.\n\nLe launcher va la faire (quelques minutes, sans votre disque ni toucher à vos sauvegardes), puis le jeu démarrera."),
                                        Title, MessageBoxButtons.OKCancel, MessageBoxIcon.Information);
                if (r == DialogResult.OK && File.Exists(launcher))
                    Process.Start(new ProcessStartInfo(launcher, "--update " + Game.Id) { WorkingDirectory = root });
                return 1;
            }
            if (!Game.Installed(root))
            {
                string launcher = P("OPUC Launcher.exe");
                var r = MessageBox.Show(Tr.T("Le jeu n'est pas encore installé.\n\nOuvrir le launcher pour l'installer depuis votre disque du jeu ?"),
                                        Title, MessageBoxButtons.YesNo, MessageBoxIcon.Information);
                if (r == DialogResult.Yes && File.Exists(launcher))
                    Process.Start(new ProcessStartInfo(launcher) { WorkingDirectory = root });
                return 1;
            }
            // un seul exemplaire du jeu à la fois (même dossier de sauvegardes)
            bool created;
            using (var mutex = new Mutex(true, Game.MutexName(root), out created))
            {
                if (!created)
                {
                    MessageBox.Show(Tr.T("Le jeu est déjà lancé."), Title, MessageBoxButtons.OK, MessageBoxIcon.Information);
                    return 1;
                }
                return Run(exe);
            }
        }

        static bool ConsoleWanted()
        {
            try
            {
                string ini = P("opuc.ini");
                if (!File.Exists(ini)) return false;
                return File.ReadAllLines(ini).Any(l => l.Replace(" ", "") == "console=1");
            }
            catch { return false; }
        }

        static int Run(string exe)
        {
            string dir = Game.Dir(root);
            var psi = new ProcessStartInfo(exe, "\"" + Path.Combine(dir, "jeu") + "\"");
            psi.WorkingDirectory = dir;  // sauvegardes dans nand\, icônes dans textures\ (propres à l'épisode)
            psi.UseShellExecute = false;
            psi.EnvironmentVariables["PATH"] = dir + ";" + psi.EnvironmentVariables["PATH"];  // game.dll de l'épisode
            psi.EnvironmentVariables["OPUC_INI"] = P("opuc.ini");  // réglages communs aux deux jeux
            // sauvegardes des autres épisodes visibles depuis celui-ci (UC2 importe celle d'UC1) :
            // TitleID = 4 premiers caractères du Game ID en hexadécimal -> <racine>\<ID>\nand
            var links = new StringBuilder();
            foreach (var g in Games.All)
            {
                if (g.Id == Game.Id) continue;
                links.Append(g.TitleHex).Append('=').Append(Path.Combine(g.Dir(root), "nand")).Append(';');
            }
            psi.EnvironmentVariables["OPUC_NAND_LINK"] = links.ToString();
            // rapports de plantage (runtime/crash.cpp) : <nom>.dmp écrit par le jeu, <nom>.log par nous
            string crashDir = P("logs", "plantages");
            psi.EnvironmentVariables["OPUC_CRASH_DIR"] = crashDir;
            try
            {
                if (ConsoleWanted())
                {
                    var p = Process.Start(psi);
                    p.WaitForExit();
                    return p.ExitCode;
                }
                Directory.CreateDirectory(P("logs"));
                psi.CreateNoWindow = true;
                psi.RedirectStandardOutput = true;
                psi.RedirectStandardError = true;
                psi.StandardOutputEncoding = Encoding.UTF8;  // le jeu écrit en UTF-8 (sinon accents abîmés)
                psi.StandardErrorEncoding = Encoding.UTF8;
                string logPath = P("logs", Game.Id + ".log");
                string crashName = null;
                int code;
                using (var w = new StreamWriter(logPath, false, new UTF8Encoding(false)))
                {
                    var proc = new Process { StartInfo = psi };
                    DataReceivedEventHandler h = delegate(object s, DataReceivedEventArgs e)
                    {
                        if (e.Data == null) return;
                        lock (w)
                        {
                            w.WriteLine(e.Data);
                            const string tag = "[plantage] fichier : ";
                            if (e.Data.StartsWith(tag)) crashName = e.Data.Substring(tag.Length).Trim();
                        }
                    };
                    proc.OutputDataReceived += h;
                    proc.ErrorDataReceived += h;
                    proc.Start();
                    proc.BeginOutputReadLine();
                    proc.BeginErrorReadLine();
                    proc.WaitForExit();
                    proc.WaitForExit();  // fin des lectures asynchrones
                    code = proc.ExitCode;
                    lock (w) w.Flush();
                }
                if (code != 0) ReportCrash(logPath, crashDir, crashName, code);
                return code;
            }
            catch (Exception ex)
            {
                MessageBox.Show(Tr.T("Impossible de lancer le jeu : {0}", ex.Message), Title, MessageBoxButtons.OK, MessageBoxIcon.Error);
                return 1;
            }
        }

        // Fin anormale : copie du journal dans logs\plantages\<nom>.log (à côté du .dmp du jeu), on garde
        // les 10 derniers rapports, puis message au joueur avec ouverture du dossier.
        static void ReportCrash(string logPath, string crashDir, string name, int code)
        {
            string saved = null;
            try
            {
                Directory.CreateDirectory(crashDir);
                if (string.IsNullOrEmpty(name)) name = Game.Id + "_" + DateTime.Now.ToString("yyyy-MM-dd_HH'h'mm'm'ss's'");
                saved = Path.Combine(crashDir, name + ".log");
                File.Copy(logPath, saved, true);
                var old = new DirectoryInfo(crashDir).GetFiles(Game.Id + "_*.log").OrderByDescending(f => f.LastWriteTimeUtc).Skip(10);
                foreach (var f in old)
                {
                    f.Delete();
                    string dmp = Path.ChangeExtension(f.FullName, ".dmp");
                    if (File.Exists(dmp)) File.Delete(dmp);
                }
            }
            catch { }
            if (saved == null)
            {
                MessageBox.Show(Tr.T("Le jeu s'est arrêté avec le code {0}.\n\nDétails : logs\\{1}.log", code, Game.Id), Title,
                                MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            bool dump = File.Exists(Path.ChangeExtension(saved, ".dmp"));
            string files = dump ? name + ".log + " + name + ".dmp" : name + ".log";
            var r = MessageBox.Show(Tr.T("Le jeu a planté (code {0}).\n\nUn rapport a été enregistré dans logs\\plantages :\n{1}\n\nJoignez ce(s) fichier(s) à votre signalement. Ouvrir le dossier ?",
                                         code, files), Title, MessageBoxButtons.YesNo, MessageBoxIcon.Warning);
            if (r == DialogResult.Yes)
                try { Process.Start("explorer.exe", "/select,\"" + saved + "\""); } catch { }
        }
    }
}
