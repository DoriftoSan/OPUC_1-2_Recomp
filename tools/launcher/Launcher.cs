// Launcher du portage PC de One Piece Unlimited Cruise 1 et 2 (EUR, ROUPAF et RIUPAF).
//
// Le paquet ne contient aucune donnée du jeu : à partir du disque de
// l'utilisateur (.rvz, .iso, .wbfs…), il
//   1. extrait le disque (dtk),
//   2. vérifie l'empreinte de main.dol,
//   3. recompile le code PowerPC en C++ (recomp.py, Python livré),
//   4. compile ce code en game.dll (clang + lld livrés),
// dans le dossier de l'épisode reconnu (voir Games.cs), puis lance runtime\opuc.exe.
//
// Compilé avec le csc du .NET Framework 4 intégré à Windows (C# 5).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows.Forms;

namespace OpucLauncher
{
    static class Program
    {
        [STAThread]
        static int Main(string[] args)
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            var form = new MainForm();
            // mode sans fenêtre : "OPUC Launcher.exe" --install <disque>  (journal : logs\installation.log)
            if (args.Length == 2 && args[0] == "--install") return form.InstallHeadless(args[1]) ? 0 : 1;
            // "OPUC Launcher.exe" --import-save <data.bin> : import sans question (tests)
            if (args.Length == 2 && args[0] == "--import-save") return form.ImportSave(args[1], false) ? 0 : 1;
            // RecompLauncher (recomplauncher.json) : préparation sans fenêtre, puis lancement d'un épisode
            if (args.Length >= 1 && args[0] == "--prepare") return form.Prepare(args.Skip(1).ToArray());
            if (args.Length == 2 && args[0] == "--play") return form.PlayAndWait(args[1]);
            // raccourci « One Piece Unlimited Cruise N.exe » sur un jeu pas à jour : mise à jour puis lancement
            if (args.Length == 2 && args[0] == "--update") form.AutoUpdate = Games.ById(args[1].ToUpperInvariant());
            Application.Run(form);
            return 0;
        }
    }

    class MainForm : Form
    {
        const string GameTitle = "One Piece Unlimited Cruise";
        static string AllIds { get { return string.Join(" / ", Games.All.Select(g => g.Id).ToArray()); } }

        readonly string root = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
        string P(params string[] parts) { return Path.Combine(new[] { root }.Concat(parts).ToArray()); }

        Label step, sub, langLabel, help;
        CoverPanel[] covers = new CoverPanel[2];
        ProgressBar progress;
        TextBox log;
        // un côté par épisode : jaquette, état, installer, jouer, raccourci
        Label[] gameStatus = new Label[2];
        Button[] play = new Button[2], shortcut = new Button[2], install = new Button[2];
        GameInfo installing;  // épisode en cours d'installation (reconnu d'après le disque)
        GameInfo chosen;      // épisode du côté choisi (le disque doit correspondre)
        bool updating;        // reconstruction de game.dll sans disque (« Mettre à jour et jouer »)
        bool playAfterUpdate;
        public GameInfo AutoUpdate;  // --update <ID>
        Label version;
        static readonly Color Gold = Color.FromArgb(240, 190, 60), Grey = Color.FromArgb(52, 56, 68);
        CheckBox fullscreen, mute, console;
        Button importSave;
        ComboBox language;
        // langues de la version européenne : code OPUC_LANG -> nom affiché
        static readonly string[][] Languages = {
            new[] { "fr", "Français" }, new[] { "en", "English" }, new[] { "de", "Deutsch" },
            new[] { "es", "Español" }, new[] { "it", "Italiano" } };
        Thread worker;
        StreamWriter installLog;

        static readonly Color Back = Color.FromArgb(20, 22, 28), Panel2 = Color.FromArgb(32, 35, 44), Muted = Color.FromArgb(160, 166, 180);
        static readonly Color[] Accent = { Color.FromArgb(30, 120, 205), Color.FromArgb(220, 105, 20) };  // UC1 bleu, UC2 orange
        const int CoverW = 360, CoverH = 507, Band = 142, M = 14;

        static Image Res(string name)
        {
            try
            {
                using (var st = typeof(MainForm).Assembly.GetManifestResourceStream(name))
                using (var img = Image.FromStream(st)) return new Bitmap(img);
            }
            catch { return null; }
        }

        static Button Flat(Color back, float size, bool bold)
        {
            var b = new Button { FlatStyle = FlatStyle.Flat, BackColor = back, ForeColor = Color.White, UseVisualStyleBackColor = false,
                                 Font = new Font("Segoe UI", size, bold ? FontStyle.Bold : FontStyle.Regular), Cursor = Cursors.Hand };
            b.FlatAppearance.BorderColor = ControlPaint.Light(back, 0.3f);
            b.FlatAppearance.MouseOverBackColor = ControlPaint.Light(back, 0.25f);
            return b;
        }

        public MainForm()
        {
            Font = new Font("Segoe UI", 9.5f);
            ClientSize = new Size(M * 4 + CoverW * 3, M * 2 + CoverH);
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            BackColor = Back;
            ForeColor = Color.White;
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }

            // cartes marines (tools\launcher\covers\make_covers.cs) : UC1 à gauche (bandeau en bas), UC2 à droite (bandeau en haut)
            var sides = new List<Control>();
            for (int i = 0; i < Games.All.Length; i++)
            {
                var g = Games.All[i];
                bool top = i == 1;
                var cover = new CoverPanel(Res(i == 0 ? "chart1.png" : "chart2.png"), top, Band)
                {
                    Location = new Point(i == 0 ? M : M * 3 + CoverW * 2, M), Size = new Size(CoverW, CoverH)
                };
                int y0 = top ? 0 : CoverH - Band;
                gameStatus[i] = new Label { AutoSize = false, BackColor = Color.Transparent, Location = new Point(14, y0 + 10), Size = new Size(CoverW - 28, 22),
                                            Font = new Font("Segoe UI", 10f, FontStyle.Bold) };
                play[i] = Flat(Accent[i], 12f, true);
                play[i].SetBounds(14, y0 + 36, CoverW - 28, 44);
                // jeu pas à jour : la mise à jour est faite d'abord, puis le jeu démarre
                play[i].Click += delegate { if (CanUpdate(g)) UpdateGame(g); else Play(g); };
                install[i] = Flat(Color.FromArgb(52, 56, 68), 8.75f, false);
                install[i].SetBounds(14, y0 + 88, 150, 34);
                install[i].Click += delegate { ChooseDisc(g); };
                shortcut[i] = Flat(Color.FromArgb(52, 56, 68), 8.75f, false);
                shortcut[i].SetBounds(170, y0 + 88, CoverW - 184, 34);
                shortcut[i].Click += delegate { CreateShortcut(g); };
                cover.CaptionY = i == 0 ? 257 : 392;  // sous le grand chiffre dessiné dans la carte
                covers[i] = cover;
                cover.Controls.AddRange(new Control[] { gameStatus[i], play[i], install[i], shortcut[i] });
                sides.Add(cover);
            }

            // colonne centrale : titre, réglages, progression, journal
            int x = M * 2 + CoverW, w = CoverW;
            var title = new Label { Text = "One Piece\nUnlimited Cruise", Font = new Font("Segoe UI", 20f, FontStyle.Bold), AutoSize = false,
                                    TextAlign = ContentAlignment.MiddleCenter, Location = new Point(x, M + 4), Size = new Size(w, 80) };
            var episodes = new Label { Text = "1  ·  2", Font = new Font("Segoe UI", 11f, FontStyle.Bold), ForeColor = Color.FromArgb(240, 190, 60),
                                       AutoSize = false, TextAlign = ContentAlignment.MiddleCenter, Location = new Point(x, M + 84), Size = new Size(w, 22) };
            sub = new Label { AutoSize = false, ForeColor = Muted, TextAlign = ContentAlignment.TopCenter, Location = new Point(x, M + 110), Size = new Size(w, 36) };

            langLabel = new Label { AutoSize = true, Location = new Point(x, M + 160) };
            language = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(x + 110, M + 156), Size = new Size(130, 24) };
            foreach (var l in Languages) language.Items.Add(l[1]);
            // par défaut : langue de Windows si le jeu la propose, sinon anglais
            string sys = Tr.DefaultCode();
            language.SelectedIndex = Array.FindIndex(Languages, l => l[0] == sys);
            fullscreen = new CheckBox { AutoSize = true, Location = new Point(x, M + 192) };
            mute = new CheckBox { AutoSize = true, Location = new Point(x, M + 216) };
            console = new CheckBox { AutoSize = true, Location = new Point(x, M + 240) };

            importSave = Flat(Color.FromArgb(52, 56, 68), 8.75f, false);
            importSave.SetBounds(x, M + 270, w, 32);
            importSave.Click += delegate { ChooseSave(); };

            step = new Label { AutoSize = false, ForeColor = Muted, Location = new Point(x, M + 312), Size = new Size(w, 20) };
            progress = new ProgressBar { Location = new Point(x, M + 334), Size = new Size(w, 14) };
            // accès au menu des options en jeu
            help = new Label { AutoSize = false, ForeColor = Color.FromArgb(240, 190, 60), Location = new Point(x, M + 354), Size = new Size(w, 38) };
            log = new TextBox { Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical, Location = new Point(x, M + 396), Size = new Size(w, CoverH - 396 - 20),
                                Font = new Font("Consolas", 8.5f), BackColor = Panel2, ForeColor = Color.FromArgb(205, 210, 220), BorderStyle = BorderStyle.FixedSingle };

            Controls.AddRange(sides.ToArray());
            // version du launcher, sous le journal
            version = new Label { AutoSize = false, ForeColor = Muted, TextAlign = ContentAlignment.BottomRight, Font = new Font("Segoe UI", 8.25f),
                                  Location = new Point(x, M + CoverH - 18), Size = new Size(w, 18), Text = "Launcher v" + ShortVersion };
            Controls.AddRange(new Control[] { title, episodes, sub, langLabel, language, fullscreen, mute, console, importSave, step, progress, help, log, version });
            // ancienne disposition (UC1 seul, game.dll dans runtime\) : on range UC1 dans son dossier
            if (Games.MigrateOld(root) && File.Exists(ShortcutPath(Games.All[0]))) CreateShortcut(Games.All[0]);
            LoadSettings();
            ApplyTexts();
            EventHandler save = delegate { SaveSettings(); };
            fullscreen.CheckedChanged += save;
            mute.CheckedChanged += save;
            console.CheckedChanged += save;
            language.SelectedIndexChanged += save;
            language.SelectedIndexChanged += delegate { ApplyTexts(); };  // l'interface suit la langue du jeu
            FormClosing += delegate(object s, FormClosingEventArgs e)
            {
                if (worker != null && worker.IsAlive)
                {
                    MessageBox.Show(this, Tr.T("L'installation est en cours, merci de patienter."), Text);
                    e.Cancel = true;
                    return;
                }
            };
            RefreshState();
            Shown += delegate
            {
                if (AutoUpdate != null && CanUpdate(AutoUpdate)) UpdateGame(AutoUpdate);
                else UpdateIconsIfNeeded();
            };
            // retour sur la fenêtre : raccourci supprimé du bureau entre-temps -> bouton de nouveau visible
            Activated += delegate { RefreshState(); };
            Log(Tr.T("Dossier : {0}", root));
            if (!File.Exists(P("toolchain", "bin", "clang-cl.exe")))
                Log(Tr.T("⚠ Paquet incomplet : dossier toolchain introuvable."));
        }

        // ---- langue de l'interface (= langue choisie pour le jeu) --------------------
        void ApplyTexts()
        {
            Tr.SetLanguage(Languages[Math.Max(0, language.SelectedIndex)][0]);
            Text = Tr.T("{0} — portage PC", GameTitle);
            sub.Text = Tr.T("Recompilation statique des versions Wii européennes ({0})", AllIds);
            foreach (var b in play) b.Text = Tr.T("Jouer");
            fullscreen.Text = Tr.T("Plein écran");
            mute.Text = Tr.T("Couper le son");
            console.Text = Tr.T("Afficher la console (diagnostic)");
            importSave.Text = Tr.T("Importer une sauvegarde Wii…");
            langLabel.Text = Tr.T("Langue du jeu :");
            covers[0].Caption = Tr.T("Le Trésor sous les flots").ToUpperInvariant();
            covers[1].Caption = Tr.T("L'Éveil d'un héros").ToUpperInvariant();
            help.Text = Tr.T("Options en jeu : touche F10, ou appuyer sur les deux sticks de la manette en même temps.");
            language.Left = langLabel.Right + 6;
            RefreshState();
        }

        // ---- état -------------------------------------------------------------------
        void RefreshState()
        {
            bool busy = worker != null && worker.IsAlive;
            for (int i = 0; i < Games.All.Length; i++)
            {
                var g = Games.All[i];
                bool ok = g.Installed(root), mine = busy && installing == g;
                bool upd = !mine && CanUpdate(g);
                gameStatus[i].Text = mine ? Tr.T(updating ? "Mise à jour en cours…" : ok ? "Mise à jour des icônes de manette…" : "Installation en cours…")
                                   : upd ? Tr.T("⬆ Mise à jour disponible") : ok ? Tr.T("✔ Jeu installé, prêt à jouer.") : Tr.T("Non installé");
                gameStatus[i].ForeColor = mine ? Color.FromArgb(120, 190, 255) : upd ? Gold : ok ? Color.FromArgb(120, 225, 130) : Color.FromArgb(255, 180, 70);
                // mise à jour obligatoire avant de jouer : « Mettre à jour et jouer », en surbrillance
                play[i].Enabled = upd ? !busy : ok && !mine;
                play[i].Text = Tr.T(upd ? "Mettre à jour et jouer" : "Jouer");
                var pb = !play[i].Enabled ? Color.FromArgb(70, 74, 86) : upd ? Gold : Accent[i];
                play[i].BackColor = pb;
                play[i].ForeColor = play[i].Enabled && upd ? Back : Color.White;
                play[i].FlatAppearance.BorderColor = play[i].Enabled ? ControlPaint.Light(pb, 0.3f) : Color.FromArgb(90, 95, 110);
                play[i].FlatAppearance.MouseOverBackColor = ControlPaint.Light(pb, 0.25f);
                shortcut[i].Enabled = ok && !mine;
                // bouton seulement tant que le raccourci n'existe pas (proposé aussi après l'installation)
                shortcut[i].Visible = !File.Exists(ShortcutPath(g));
                shortcut[i].Text = Tr.T("Créer le raccourci");
                install[i].Enabled = !busy;
                install[i].Text = Tr.T(ok ? "Réinstaller…" : "Installer…");
            }
            importSave.Enabled = !busy;
        }

        void Log(string line)
        {
            if (prepareOut != null) lock (prepareOut) prepareOut.WriteLine(line);
            if (headless) { lock (log) { if (installLog != null) { installLog.WriteLine(line); installLog.Flush(); } } return; }
            if (InvokeRequired) { BeginInvoke(new Action<string>(Log), line); return; }
            log.AppendText(line + Environment.NewLine);
            if (installLog != null) { lock (installLog) { installLog.WriteLine(line); installLog.Flush(); } }
        }

        void Step(string text, int value, int max)
        {
            if (prepareOut != null) { Progress(max > 0 ? stageLo + (stageHi - stageLo) * value / max : stageLo, text); return; }
            if (headless) { if (max <= 0 || value == 0) Log("[" + text + "]"); return; }
            if (InvokeRequired) { BeginInvoke(new Action<string, int, int>(Step), text, value, max); return; }
            step.Text = text;
            if (max <= 0) { progress.Style = ProgressBarStyle.Marquee; }
            else { progress.Style = ProgressBarStyle.Continuous; progress.Maximum = max; progress.Value = Math.Min(value, max); }
        }

        // ---- réglages ---------------------------------------------------------------
        // opuc.ini est partagé avec le jeu (menu F10) : chacun ne réécrit que ses clés
        string SettingsPath { get { return P("opuc.ini"); } }
        bool loadingSettings;

        void LoadSettings()
        {
            loadingSettings = true;
            try
            {
                string path = File.Exists(SettingsPath) ? SettingsPath : P("launcher.ini");  // ancien nom
                if (!File.Exists(path)) return;
                foreach (var l in File.ReadAllLines(path))
                {
                    int eq = l.IndexOf('=');
                    if (eq < 0) continue;
                    string k = l.Substring(0, eq).Trim(), v = l.Substring(eq + 1).Trim();
                    bool on = v == "1";
                    if (k == "fullscreen") fullscreen.Checked = on;
                    if (k == "mute") mute.Checked = on;
                    if (k == "console") console.Checked = on;
                    if (k == "language")
                    {
                        int i = Array.FindIndex(Languages, x => x[0] == v);
                        if (i >= 0) language.SelectedIndex = i;
                    }
                }
            }
            catch { }
            finally { loadingSettings = false; }
        }

        void SaveSettings()
        {
            if (loadingSettings) return;
            try
            {
                var mine = new Dictionary<string, string> {
                    { "fullscreen", fullscreen.Checked ? "1" : "0" }, { "mute", mute.Checked ? "1" : "0" },
                    { "console", console.Checked ? "1" : "0" }, { "language", Languages[language.SelectedIndex][0] } };
                var lines = new List<string>();
                if (File.Exists(SettingsPath))
                    foreach (var l in File.ReadAllLines(SettingsPath))
                    {
                        int eq = l.IndexOf('=');
                        if (eq >= 0 && !mine.ContainsKey(l.Substring(0, eq).Trim())) lines.Add(l);
                    }
                foreach (var kv in mine) lines.Add(kv.Key + "=" + kv.Value);
                File.WriteAllLines(SettingsPath, lines.ToArray());
            }
            catch { }
        }

        // ---- lancement ----------------------------------------------------------------
        // Chaque épisode se lance par son « One Piece Unlimited Cruise N.exe » (sans console, journal
        // dans logs\<ID>.log, console si demandée dans opuc.ini) : même chemin que le raccourci.
        string GameExe(GameInfo g) { return P(g.Exe); }

        void Play(GameInfo g)
        {
            SaveSettings();
            try
            {
                var p = Process.Start(new ProcessStartInfo(GameExe(g)) { WorkingDirectory = root, UseShellExecute = false });
                p.EnableRaisingEvents = true;
                p.Exited += delegate { BeginInvoke((MethodInvoker)LoadSettings); };  // réglages modifiés en jeu (F10)
                Log(Tr.T("Jeu lancé.") + " (" + g.Title + ")");
            }
            catch (Exception ex)
            {
                MessageBox.Show(this, Tr.T("Impossible de lancer le jeu : {0}", ex.Message), Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }

        // ---- raccourci sur le bureau ----------------------------------------------------
        string ShortcutPath(GameInfo g) { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), g.Title + ".lnk"); }

        void CreateShortcut(GameInfo g)
        {
            if (Environment.GetEnvironmentVariable("RECOMPLAUNCHER") == "1") return;
            try
            {
                var link = (IShellLinkW)new ShellLink();
                link.SetPath(GameExe(g));
                link.SetWorkingDirectory(root);
                link.SetIconLocation(GameExe(g), 0);
                link.SetDescription(g.Title);
                ((System.Runtime.InteropServices.ComTypes.IPersistFile)link).Save(ShortcutPath(g), true);
                Log(Tr.T("Raccourci créé sur le bureau : {0}", g.Title));
                RefreshState();
            }
            catch (Exception ex)
            {
                MessageBox.Show(this, Tr.T("Impossible de créer le raccourci : {0}", ex.Message), Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }

        // ---- import d'une sauvegarde Wii (data.bin du menu Données de la Wii) ----------
        void ChooseSave()
        {
            using (var dlg = new OpenFileDialog())
            {
                dlg.Title = Tr.T("Sauvegarde Wii copiée sur carte SD (data.bin)");
                dlg.Filter = Tr.T("Sauvegarde Wii") + " (*.bin)|*.bin|" + Tr.T("Tous les fichiers") + " (*.*)|*.*";
                if (dlg.ShowDialog(this) != DialogResult.OK) return;
                ImportSave(dlg.FileName, true);
            }
        }

        // Le jeu est reconnu d'après le TitleID de la sauvegarde ; l'ancienne sauvegarde est déplacée
        // dans <ID>\sauvegardes_precedentes\<date>, jamais effacée.
        public bool ImportSave(string path, bool interactive)
        {
            if (!interactive) headless = true;  // pas de fenêtre : Log ne passe pas par l'interface
            Action<string, MessageBoxIcon> say = delegate(string msg, MessageBoxIcon icon)
            {
                if (interactive) MessageBox.Show(this, msg, Text, MessageBoxButtons.OK, icon);
                else Console.Error.WriteLine(msg);
            };
            WiiSave save;
            try { save = WiiSave.Read(path); }
            catch (Exception ex) { say(Tr.T("Ce fichier n'est pas une sauvegarde Wii lisible.\n\n{0}", ex.Message), MessageBoxIcon.Error); return false; }
            var g = Games.All.FirstOrDefault(x => x.TitleHex == save.TitleHex);
            if (g == null) { say(Tr.T("Cette sauvegarde appartient à un autre jeu (code {0}), pas à One Piece Unlimited Cruise 1 ou 2 en version européenne.", save.TitleCode), MessageBoxIcon.Warning); return false; }
            if (g.Running(root)) { say(Tr.T("{0} est lancé : quittez le jeu avant d'importer une sauvegarde.", g.Title), MessageBoxIcon.Warning); return false; }

            string dataDir = g.SaveDir(root);
            string backup = Path.Combine(g.Dir(root), "sauvegardes_precedentes", DateTime.Now.ToString("yyyy-MM-dd_HH-mm-ss"));
            bool hasOld = Directory.Exists(dataDir) && Directory.EnumerateFileSystemEntries(dataDir).Any();
            if (interactive)
            {
                string q = Tr.T("Importer cette sauvegarde de {0} ?", g.Title);
                if (hasOld) q += "\n\n" + Tr.T("La sauvegarde actuelle ne sera pas effacée : elle sera déplacée dans {0}.", backup.Substring(root.Length + 1));
                if (MessageBox.Show(this, q, Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return false;
            }
            try
            {
                bool moved = save.Install(dataDir, backup);
                Log(Tr.T("Sauvegarde Wii importée pour {0} ({1} fichiers).", g.Title, save.Files.Count(f => !f.IsDir) + 1));
                if (moved) Log(Tr.T("Ancienne sauvegarde conservée dans {0}", backup.Substring(root.Length + 1)));
                if (!interactive) Console.Error.WriteLine(Tr.T("Sauvegarde Wii importée pour {0} ({1} fichiers).", g.Title, save.Files.Count(f => !f.IsDir) + 1));
                else MessageBox.Show(this, Tr.T("Sauvegarde importée. Elle sera chargée au prochain lancement de {0}.", g.Title), Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
                return true;
            }
            catch (Exception ex) { say(Tr.T("Impossible d'importer la sauvegarde : {0}", ex.Message), MessageBoxIcon.Error); return false; }
        }

        // ---- installation -------------------------------------------------------------
        void ChooseDisc(GameInfo g)
        {
            chosen = g;
            using (var dlg = new OpenFileDialog())
            {
                dlg.Title = Tr.T("Votre copie de {0} (Wii, Europe)", g.Title);
                dlg.Filter = Tr.T("Images de disque Wii") + " (*.rvz;*.iso;*.wbfs;*.ciso;*.gcz;*.wia;*.nfs)|*.rvz;*.iso;*.wbfs;*.ciso;*.gcz;*.wia;*.nfs|" +
                             Tr.T("Tous les fichiers") + " (*.*)|*.*";
                if (dlg.ShowDialog(this) != DialogResult.OK) return;
                string disc = dlg.FileName;

                var drive = new DriveInfo(Path.GetPathRoot(root));
                long needGb = 6;
                if (drive.AvailableFreeSpace < needGb * 1024L * 1024 * 1024)
                {
                    MessageBox.Show(this, Tr.T("Il faut environ {0} Go libres sur {1} (le jeu extrait occupe 3,7 Go).", needGb, drive.Name),
                                    Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    return;
                }
                log.Clear();
                updating = false;
                worker = new Thread(delegate() { InstallThread(delegate { Install(disc); }); }) { IsBackground = true };
                worker.Start();
                RefreshState();
            }
        }

        public bool InstallHeadless(string disc)
        {
            headless = true;
            try
            {
                Directory.CreateDirectory(P("logs"));
                installLog = new StreamWriter(P("logs", "installation.log"), false, new UTF8Encoding(false));
                Install(disc);
                return true;
            }
            catch (Exception ex) { Log(Tr.T("✖ Échec : {0}", ex.Message)); return false; }
            finally { if (installLog != null) installLog.Close(); }
        }

        bool headless;

        // ---- RecompLauncher ---------------------------------------------------------------------
        // "OPUC Launcher.exe" --prepare [--uc1=<disque>] [--uc2=<disque>] [--game <disque>]
        //   Étape de préparation déclarée dans recomplauncher.json : aucune fenêtre ni question, une
        //   ligne « progress <0..1> <texte> » par étape sur la sortie standard, code 0 si tout va bien.
        //   - disque fourni et épisode pas encore extrait : installation complète ;
        //   - épisode déjà extrait (<ID>\jeu) : game.dll reconstruit seulement si le paquet a changé
        //     depuis (empreinte <ID>\build.version), sans avoir besoin du disque ;
        //   - mauvaise copie : « wrong-input <roupaf|riupaf> <raison> », code 2.
        // "OPUC Launcher.exe" --play <ROUPAF|RIUPAF> : lance l'épisode et attend la fin du jeu.
        TextWriter prepareOut;
        double stageLo, stageHi, sliceLo = 0, sliceHi = 1, lastFrac = -1;
        string lastText;

        void Stage(double lo, double hi) { stageLo = lo; stageHi = hi; }

        void Progress(double f, string text)
        {
            double g = sliceLo + (sliceHi - sliceLo) * Math.Max(0, Math.Min(1, f));
            lock (prepareOut)
            {
                if (text == lastText && g - lastFrac < 0.005) return;
                lastText = text; lastFrac = g;
                prepareOut.WriteLine("progress " + g.ToString("0.000", System.Globalization.CultureInfo.InvariantCulture) + " " + text);
            }
        }

        string StampPath(GameInfo g) { return g.StampPath(root); }
        string ExtractedMark(GameInfo g) { return g.ExtractedMark(root); }
        bool Extracted(GameInfo g) { return g.Extracted(root); }
        string BuildVersion(GameInfo g) { return Games.BuildVersion(root, g); }

        // empreinte attendue, calculée une fois par épisode (les fichiers du paquet ne changent pas pendant que le launcher tourne)
        readonly Dictionary<string, string> buildVersionCache = new Dictionary<string, string>();

        // jeu construit avec un ancien paquet (ou reconstruction interrompue) et disque encore extrait :
        // la mise à jour reconstruit game.dll sans redemander le disque
        bool CanUpdate(GameInfo g)
        {
            try
            {
                string v;
                if (!buildVersionCache.TryGetValue(g.Id, out v)) buildVersionCache[g.Id] = v = BuildVersion(g);
                return g.NeedsUpdate(root, v);
            }
            catch { return false; }
        }

        // « 1.0.3.0 » -> « 1.0.3 »
        static string ShortVersion
        {
            get { var v = typeof(MainForm).Assembly.GetName().Version; return v.Major + "." + v.Minor + "." + v.Build; }
        }

        bool BuildCurrent(GameInfo g)
        {
            try { return g.Installed(root) && File.Exists(StampPath(g)) && File.ReadAllText(StampPath(g)).Trim() == BuildVersion(g); }
            catch { return false; }
        }

        public int Prepare(string[] args)
        {
            headless = true;
            prepareOut = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true };
            var discs = new Dictionary<GameInfo, string>();
            var anyDiscs = new List<string>();  // --game <disque> : épisode reconnu d'après le disque (convention des recomps)
            for (int k = 0; k < args.Length; k++)
            {
                string a = args[k];
                for (int i = 0; i < Games.All.Length; i++)
                    if (a.StartsWith("--uc" + (i + 1) + "=") && a.Length > 6) discs[Games.All[i]] = a.Substring(6);
                if (a.StartsWith("--game=") && a.Length > 7) anyDiscs.Add(a.Substring(7));
                else if (a == "--game" && k + 1 < args.Length) anyDiscs.Add(args[++k]);
            }
            GameInfo current = null;
            try
            {
                Directory.CreateDirectory(P("logs"));
                installLog = new StreamWriter(P("logs", "installation.log"), false, new UTF8Encoding(false));
                // copie absente (disque déplacé ou supprimé) : l'épisode déjà extrait se reconstruit sans elle
                foreach (var g in discs.Keys.ToList())
                    if (!File.Exists(discs[g]) && Extracted(g)) { Log(Tr.T("Disque : {0}", discs[g]) + " (absent, jeu déjà extrait)"); discs.Remove(g); }
                // copies fournies : on vérifie d'abord qu'elles sont les bonnes, avant tout travail long
                foreach (var kv in discs) { current = chosen = kv.Key; Identify(kv.Value); }
                current = chosen = null;
                foreach (var d in anyDiscs)
                {
                    if (!File.Exists(d) && Games.All.Any(Extracted)) continue;
                    var g = Identify(d);
                    if (!discs.ContainsKey(g)) discs[g] = d;
                }
                var todo = new List<GameInfo>();
                foreach (var g in Games.All)
                {
                    if (BuildCurrent(g)) { if (IconsOutdated(g)) todo.Add(g); }
                    else if (Extracted(g) || discs.ContainsKey(g)) todo.Add(g);
                }
                if (todo.Count == 0)
                {
                    if (!Games.All.Any(g => g.Installed(root)))
                        throw new Exception(Tr.T("aucun disque fourni : choisissez votre copie du jeu."));
                    prepareOut.WriteLine("progress 1 Already built");
                    return 0;
                }
                for (int i = 0; i < todo.Count; i++)
                {
                    var g = todo[i];
                    current = chosen = g;
                    sliceLo = (double)i / todo.Count; sliceHi = (double)(i + 1) / todo.Count;
                    if (BuildCurrent(g)) { Stage(0, 1); Step(Tr.T("Mise à jour des icônes de manette…") + " (" + g.Title + ")", 0, 0); BuildIcons(g); }
                    else if (Extracted(g)) Build(g);
                    else Install(discs[g]);
                }
                sliceLo = 0; sliceHi = 1;
                Progress(1, Tr.T("Installation terminée."));
                return 0;
            }
            catch (WrongInputException ex)
            {
                Log(Tr.T("✖ Échec : {0}", ex.Message));
                prepareOut.WriteLine("wrong-input " + (current ?? Games.All[0]).Id.ToLowerInvariant() + " " + ex.Message);
                return 2;
            }
            catch (Exception ex) { Log(Tr.T("✖ Échec : {0}", ex.Message)); return 1; }
            finally { if (installLog != null) installLog.Close(); }
        }

        public int PlayAndWait(string id)
        {
            var g = Games.ById(id.ToUpperInvariant());
            if (g == null) return 1;
            using (var p = Process.Start(new ProcessStartInfo(P(g.Exe)) { WorkingDirectory = root, UseShellExecute = false }))
            {
                p.WaitForExit();
                return p.ExitCode;
            }
        }

        // Mise à jour : le paquet a changé depuis la construction de game.dll (empreinte build.version),
        // on reconstruit à partir du disque déjà extrait dans <ID>\jeu, sans redemander le disque.
        void UpdateGame(GameInfo g)
        {
            if (worker != null && worker.IsAlive) return;
            chosen = installing = g;
            updating = playAfterUpdate = true;
            log.Clear();
            worker = new Thread(delegate() { InstallThread(delegate
            {
                var sw = Stopwatch.StartNew();
                Log(Tr.T("Mise à jour de {0} vers la version {1}…", g.Title, ShortVersion));
                Build(g);
                Log(Tr.T("✔ Mise à jour terminée en {0:0} min {1:00} s.", Math.Floor(sw.Elapsed.TotalMinutes), sw.Elapsed.Seconds));
            }); }) { IsBackground = true };
            worker.Start();
            RefreshState();
        }

        void InstallThread(Action work)
        {
            bool ok = false;
            try
            {
                Directory.CreateDirectory(P("logs"));
                installLog = new StreamWriter(P("logs", "installation.log"), false, new UTF8Encoding(false));
                work();
                ok = true;
            }
            catch (Exception ex)
            {
                Log("");
                Log(Tr.T("✖ Échec : {0}", ex.Message));
            }
            finally
            {
                // fermé sur le fil de la fenêtre, après les lignes du journal encore en attente (Log -> BeginInvoke)
                BeginInvoke(new Action(delegate
                {
                    if (installLog != null) { lock (installLog) installLog.Close(); installLog = null; }
                    bool upd = updating;
                    updating = false;
                    Step(upd ? Tr.T(ok ? "Mise à jour terminée." : "Mise à jour interrompue.") : Tr.T(ok ? "Installation terminée." : "Installation interrompue."), ok ? 1 : 0, 1);
                    RefreshState();
                    if (ok && upd)
                    {
                        if (File.Exists(ShortcutPath(installing))) CreateShortcut(installing);
                        if (playAfterUpdate) Play(installing);
                    }
                    else if (ok && installing != null && File.Exists(ShortcutPath(installing)))
                        CreateShortcut(installing);  // réinstallation : raccourci refait (icône à jour), sans question
                    else if (ok && installing != null)
                    {
                        if (MessageBox.Show(this, Tr.T("Installation terminée !\n\nCréer un raccourci « {0} » sur le bureau pour lancer le jeu directement ?", installing.Title),
                                            Text, MessageBoxButtons.YesNo, MessageBoxIcon.Information) == DialogResult.Yes)
                            CreateShortcut(installing);
                    }
                    else MessageBox.Show(this, Tr.T("L'installation a échoué. Le détail est dans la fenêtre et dans logs\\installation.log."), Text,
                                         MessageBoxButtons.OK, MessageBoxIcon.Error);
                }));
            }
        }

        void Install(string disc)
        {
            string dtk = P("toolchain", "dtk.exe");
            var sw = Stopwatch.StartNew();

            // 1. identification du disque
            Stage(0, 0.02);
            Step(Tr.T("1/5 — Identification du disque…"), 0, 0);
            var game = Identify(disc);
            installing = game;
            if (!headless) BeginInvoke((MethodInvoker)RefreshState);
            string dir = game.Dir(root), gameDir = Path.Combine(dir, "jeu"), dll = Path.Combine(dir, "game.dll");

            // 2. extraction
            Stage(0.02, 0.30);
            Step(Tr.T("2/5 — Extraction du disque (3,7 Go, quelques minutes)…"), 0, 0);
            Directory.CreateDirectory(dir);
            File.Delete(ExtractedMark(game));
            if (Directory.Exists(gameDir)) Directory.Delete(gameDir, true);
            File.Delete(dll);
            Run(dtk, "disc extract -q " + Quote(disc) + " " + Quote(gameDir), null, true);
            string dol = Path.Combine(gameDir, "sys", "main.dol");
            if (!File.Exists(dol)) throw new Exception(Tr.T("extraction incomplète (sys\\main.dol absent)."));
            Build(game);
            Log(Tr.T("✔ Installation terminée en {0:0} min {1:00} s.", Math.Floor(sw.Elapsed.TotalMinutes), sw.Elapsed.Seconds));
        }

        // Reconnaît l'épisode d'une image de disque (refus : WrongInputException, la copie est en cause)
        GameInfo Identify(string disc)
        {
            Log(Tr.T("Disque : {0}", disc));
            string info;
            try { info = Run(P("toolchain", "dtk.exe"), "disc info " + Quote(disc), null, false); }
            catch (Exception) { throw new WrongInputException(Tr.T("ce fichier n'est pas une image de disque reconnue.")); }
            var m = Regex.Match(info, @"Game ID:\s*(\w+)");
            if (!m.Success) throw new WrongInputException(Tr.T("ce fichier n'est pas une image de disque reconnue."));
            var game = Games.ById(m.Groups[1].Value);
            if (game == null)
                throw new WrongInputException(Tr.T("ce disque est {0}, or ce portage attend la version européenne {1}.", m.Groups[1].Value, AllIds));
            if (chosen != null && game != chosen)
                throw new WrongInputException(Tr.T("ce disque est {0}, or ce portage attend la version européenne {1}.", game.Title + " (" + game.Id + ")", chosen.Title + " (" + chosen.Id + ")"));
            Log(Tr.T("Disque reconnu : {0}.", game.Title + " (" + game.Id + ")"));
            return game;
        }

        // Vérifie main.dol, recompile et compile game.dll à partir du disque déjà extrait dans <ID>\jeu
        void Build(GameInfo game)
        {
            string work = P("work");
            string GameId = game.Id, dir = game.Dir(root), gameDir = Path.Combine(dir, "jeu"), dll = Path.Combine(dir, "game.dll");
            string dol = Path.Combine(gameDir, "sys", "main.dol");
            File.WriteAllText(ExtractedMark(game), "");  // Build n'est appelé que sur un disque entièrement extrait
            File.Delete(dll);
            File.Delete(StampPath(game));

            // 3. empreinte de l'exécutable
            Stage(0.30, 0.32);
            Step(Tr.T("3/5 — Vérification de l'exécutable du jeu…"), 0, 0);
            string expected = Regex.Match(File.ReadAllText(P("sdk", "config", GameId, "config.yml")), @"^hash:\s*(\w+)", RegexOptions.Multiline).Groups[1].Value;
            string actual;
            using (var sha = SHA1.Create()) using (var f = File.OpenRead(dol))
                actual = string.Concat(sha.ComputeHash(f).Select(b => b.ToString("x2")));
            if (!string.Equals(actual, expected, StringComparison.OrdinalIgnoreCase))
                throw new WrongInputException(Tr.T("main.dol ne correspond pas à la version attendue (SHA-1 {0}).", actual));
            Log(Tr.T("main.dol vérifié (SHA-1 {0}).", actual));

            // 4. recompilation PowerPC -> C++
            Stage(0.32, 0.40);
            Step(Tr.T("4/5 — Recompilation du code PowerPC en C++…"), 0, 0);
            if (Directory.Exists(work)) Directory.Delete(work, true);
            string genDir = Path.Combine(work, "gen"), objDir = Path.Combine(work, "obj");
            Directory.CreateDirectory(genDir);
            Directory.CreateDirectory(objDir);
            Run(P("toolchain", "python", "python.exe"),
                "-I -X utf8 " + Quote(P("sdk", "recomp", "recomp.py")) + " " + Quote(P("sdk", "config", GameId)) + " " + Quote(genDir) + " " + Quote(dol),
                root, true);

            // 5. compilation (en parallèle) puis édition des liens
            var sources = Directory.GetFiles(genDir, "*.cpp").OrderBy(s => s).ToList();
            sources.Add(P("sdk", "src", "game_stub.cpp"));
            int done = 0, total = sources.Count, failed = 0;
            string clang = P("toolchain", "bin", "clang-cl.exe");
            string flags = "-c -X -O2 -EHsc -GS- -DOPUC_GAME_DLL -fno-strict-aliasing -clang:-fno-finite-loops -w -nologo " +
                           "-I" + Quote(P("sdk", "include")) + " -I" + Quote(genDir);
            Stage(0.40, 0.97);
            Step(Tr.T("5/5 — Compilation ({0} fichiers)…", total), 0, total + 1);
            var queue = new Queue<string>(sources);
            int jobs = Math.Max(1, Environment.ProcessorCount);
            var threads = new List<Thread>();
            for (int j = 0; j < jobs; j++)
            {
                var t = new Thread(delegate()
                {
                    while (true)
                    {
                        string src;
                        lock (queue) { if (queue.Count == 0 || failed > 0) return; src = queue.Dequeue(); }
                        string obj = Path.Combine(objDir, Path.GetFileNameWithoutExtension(src) + ".obj");
                        try { Run(clang, flags + " -Fo" + Quote(obj) + " " + Quote(src), null, true); }
                        catch (Exception ex) { Interlocked.Increment(ref failed); Log(ex.Message); }
                        int n = Interlocked.Increment(ref done);
                        Step(Tr.T("5/5 — Compilation : {0} / {1} fichiers…", n, total), n, total + 1);
                    }
                });
                t.IsBackground = true;
                t.Start();
                threads.Add(t);
            }
            foreach (var t in threads) t.Join();
            if (failed > 0) throw new Exception(Tr.T("la compilation a échoué."));

            Step(Tr.T("5/5 — Édition des liens de game.dll…"), total, total + 1);
            string rsp = Path.Combine(work, "link.rsp");
            var lines = Directory.GetFiles(objDir, "*.obj").Select(Quote).ToList();
            lines.AddRange(new[] { "-dll", "-noentry", "-nodefaultlib", "-machine:x64",
                                   "-out:" + Quote(dll),
                                   Quote(P("sdk", "lib", "opuc.lib")), Quote(P("sdk", "lib", "vcruntime140.lib")),
                                   Quote(P("sdk", "lib", "ucrtbase.lib")), "-def:" + Quote(P("sdk", "lib", "game.def")) });
            File.WriteAllLines(rsp, lines);
            Run(P("toolchain", "bin", "lld-link.exe"), "@" + Quote(rsp), null, true);
            if (!File.Exists(dll)) throw new Exception("game.dll n'a pas été produit.");

            Stage(0.97, 1);
            BuildIcons(game);

            Log(Tr.T("Nettoyage des fichiers intermédiaires…"));
            try { Directory.Delete(work, true); } catch { }
            File.WriteAllText(StampPath(game), BuildVersion(game));
        }

        // ---- icônes de manette (Xbox, PlayStation, Switch) ------------------------------------------------------------------
        // Textures d'interface retouchées depuis le disque (<ID>\textures\, lues par le jeu).
        // textures\version contient l'empreinte du manifeste et du script : si une mise à jour du
        // paquet les change, le launcher régénère les icônes au démarrage (sans réinstaller).
        string IconsManifest(GameInfo g) { return P("sdk", "icons", g.Id == "ROUPAF" ? "manifest.json" : "manifest_" + g.Id + ".json"); }

        string IconsVersion(GameInfo g)
        {
            using (var sha = SHA1.Create())
            {
                var data = File.ReadAllBytes(IconsManifest(g)).Concat(File.ReadAllBytes(P("sdk", "icons", "xbox_icons.py"))).ToArray();
                return string.Concat(sha.ComputeHash(data).Select(b => b.ToString("x2")));
            }
        }

        bool IconsOutdated(GameInfo g)
        {
            try
            {
                if (!g.Installed(root) || !File.Exists(IconsManifest(g))) return false;
                string stamp = Path.Combine(g.Dir(root), "textures", "version");
                return !File.Exists(stamp) || File.ReadAllText(stamp).Trim() != IconsVersion(g);
            }
            catch { return false; }
        }

        void BuildIcons(GameInfo g)
        {
            string textures = Path.Combine(g.Dir(root), "textures"), manifest = IconsManifest(g);
            if (Directory.Exists(textures)) Directory.Delete(textures, true);
            if (!File.Exists(manifest)) { Log(Tr.T("Icônes de manette : pas encore disponibles pour cet épisode (boutons Wii affichés).")); return; }
            try
            {
                Log(Tr.T("Icônes de manette (Xbox, PlayStation, Switch) à la place des boutons Wii…"));
                Run(P("toolchain", "python", "python.exe"),
                    "-I -X utf8 " + Quote(P("sdk", "icons", "xbox_icons.py")) + " " + Quote(Path.Combine(g.Dir(root), "jeu", "files")) + " " +
                    Quote(P("sdk", "icons", "kenney")) + " " + Quote(manifest) + " " + Quote(textures),
                    root, true);
                File.WriteAllText(Path.Combine(textures, "version"), IconsVersion(g));
            }
            catch (Exception ex) { Log(Tr.T("⚠ Icônes de manette non générées : {0}", ex.Message)); }
        }

        // au démarrage : icônes d'un épisode installé à régénérer après une mise à jour du paquet
        void UpdateIconsIfNeeded()
        {
            var todo = Games.All.Where(IconsOutdated).ToList();
            if (todo.Count == 0) return;
            worker = new Thread(delegate()
            {
                foreach (var g in todo)
                {
                    installing = g;
                    Step(Tr.T("Mise à jour des icônes de manette…") + " (" + g.Title + ")", 0, 0);
                    BuildIcons(g);
                }
                installing = null;
                BeginInvoke(new Action(delegate { Step(Tr.T("Icônes de manette à jour."), 1, 1); RefreshState(); }));
            }) { IsBackground = true };
            worker.Start();
            RefreshState();
        }

        // Lance un outil, renvoie sa sortie ; exception si le code de retour est non nul
        string Run(string exe, string args, string cwd, bool echo)
        {
            var psi = new ProcessStartInfo(exe, args)
            {
                UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true,
                WorkingDirectory = cwd ?? root,
                StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
            };
            psi.EnvironmentVariables["PATH"] = P("toolchain", "bin") + ";" + Environment.GetFolderPath(Environment.SpecialFolder.System);
            psi.EnvironmentVariables["INCLUDE"] = "";
            psi.EnvironmentVariables["LIB"] = "";
            psi.EnvironmentVariables["NO_COLOR"] = "1";
            var sb = new StringBuilder();
            using (var p = new Process { StartInfo = psi })
            {
                DataReceivedEventHandler h = delegate(object s, DataReceivedEventArgs e)
                {
                    if (e.Data == null) return;
                    string line = Regex.Replace(e.Data, @"\x1b\[[0-9;]*m", "");
                    lock (sb) sb.AppendLine(line);
                    if (echo && line.Trim().Length > 0) Log("  " + line);
                };
                p.OutputDataReceived += h;
                p.ErrorDataReceived += h;
                p.Start();
                p.BeginOutputReadLine();
                p.BeginErrorReadLine();
                p.WaitForExit();
                if (p.ExitCode != 0)
                    throw new Exception(Tr.T("{0} a échoué (code {1}).", Path.GetFileName(exe), p.ExitCode) + (echo ? "" : Environment.NewLine + sb));
            }
            return sb.ToString();
        }

        static string Quote(string s) { return "\"" + s + "\""; }
    }

    // Jaquette en fond (remplissage, recadrée au centre) + bandeau sombre semi-transparent
    // qui se fond dans l'image : les textes et boutons du bandeau restent lisibles.
    class CoverPanel : Panel
    {
        readonly Image cover;
        readonly bool top;
        readonly int band;
        Bitmap cache;

        public CoverPanel(Image cover, bool top, int band)
        {
            this.cover = cover; this.top = top; this.band = band;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
            BackColor = Color.Black;
        }

        protected override void OnResize(EventArgs e) { if (cache != null) { cache.Dispose(); cache = null; } base.OnResize(e); }

        Bitmap Render()
        {
            var bmp = new Bitmap(Math.Max(1, Width), Math.Max(1, Height));
            using (var g = Graphics.FromImage(bmp))
            {
                g.Clear(Color.Black);
                g.InterpolationMode = System.Drawing.Drawing2D.InterpolationMode.HighQualityBicubic;
                g.PixelOffsetMode = System.Drawing.Drawing2D.PixelOffsetMode.HighQuality;
                if (cover != null)
                {
                    float s = Math.Max((float)Width / cover.Width, (float)Height / cover.Height);
                    float w = cover.Width * s, h = cover.Height * s;
                    g.DrawImage(cover, (Width - w) / 2, (Height - h) / 2, w, h);
                }
                DrawCaption(g);
                const int fade = 70, alpha = 185;
                Color solid = Color.FromArgb(alpha, 8, 10, 16), clear = Color.FromArgb(0, 8, 10, 16);
                var r = top ? new Rectangle(0, 0, Width, band) : new Rectangle(0, Height - band, Width, band);
                using (var b = new SolidBrush(solid)) g.FillRectangle(b, r);
                var f = top ? new Rectangle(0, band, Width, fade) : new Rectangle(0, Height - band - fade, Width, fade);
                using (var lg = new System.Drawing.Drawing2D.LinearGradientBrush(new Rectangle(0, f.Y - 1, Width, fade + 2),
                                                                                top ? solid : clear, top ? clear : solid,
                                                                                System.Drawing.Drawing2D.LinearGradientMode.Vertical))
                    g.FillRectangle(lg, f);
            }
            return bmp;
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            if (cache == null) cache = Render();
            e.Graphics.DrawImageUnscaled(cache, 0, 0);
        }

        // sous-titre de l'épisode, dans la langue de l'interface, centré sur la carte
        string caption;
        public int CaptionY;
        public string Caption
        {
            get { return caption; }
            set { if (value == caption) return; caption = value; if (cache != null) { cache.Dispose(); cache = null; } Invalidate(); }
        }

        void DrawCaption(Graphics g)
        {
            if (string.IsNullOrEmpty(caption)) return;
            g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.AntiAliasGridFit;
            var sf = new StringFormat { Alignment = StringAlignment.Center };
            for (float size = 17f; size >= 11f; size -= 0.5f)
                using (var f = new Font("Georgia", size, FontStyle.Bold, GraphicsUnit.Pixel))
                {
                    if (size > 11f && g.MeasureString(caption, f).Width > Width - 24) continue;
                    using (var sh = new SolidBrush(Color.FromArgb(150, 0, 0, 0))) g.DrawString(caption, f, sh, Width / 2f + 1, CaptionY + 1.5f, sf);
                    using (var b = new SolidBrush(Color.FromArgb(255, 240, 210))) g.DrawString(caption, f, b, Width / 2f, CaptionY, sf);
                    break;
                }
        }
    }

    // la copie du jeu choisie par le joueur est en cause (mauvais disque, mauvaise version)
    class WrongInputException : Exception
    {
        public WrongInputException(string message) : base(message) { }
    }

    // raccourci .lnk via l'objet ShellLink de Windows (IShellLinkW + IPersistFile)
    [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("00021401-0000-0000-C000-000000000046")]
    class ShellLink { }

    [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("000214F9-0000-0000-C000-000000000046"),
     System.Runtime.InteropServices.InterfaceType(System.Runtime.InteropServices.ComInterfaceType.InterfaceIsIUnknown)]
    interface IShellLinkW
    {
        void GetPath([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] StringBuilder file, int max, IntPtr fd, int flags);
        void GetIDList(out IntPtr pidl);
        void SetIDList(IntPtr pidl);
        void GetDescription([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] StringBuilder name, int max);
        void SetDescription([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string name);
        void GetWorkingDirectory([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] StringBuilder dir, int max);
        void SetWorkingDirectory([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string dir);
        void GetArguments([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] StringBuilder args, int max);
        void SetArguments([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string args);
        void GetHotkey(out short hotkey);
        void SetHotkey(short hotkey);
        void GetShowCmd(out int cmd);
        void SetShowCmd(int cmd);
        void GetIconLocation([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] StringBuilder path, int max, out int icon);
        void SetIconLocation([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string path, int icon);
        void SetRelativePath([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string path, int reserved);
        void Resolve(IntPtr hwnd, int flags);
        void SetPath([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string file);
    }
}
