// Fonds « carte marine » des deux épisodes dans le launcher : dessinés entièrement par code, aucune
// image externe (les jaquettes officielles ne sont pas distribuées). Le sous-titre de l'épisode est
// écrit par le launcher, dans la langue choisie, à l'emplacement prévu (CoverPanel.Caption).
// Régénérer : csc /r:System.Drawing.dll make_covers.cs && make_covers.exe <dossier covers>
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;

static class Gen
{
    const int W = 720, H = 1014;   // 2x la taille du panneau (360x507), réduit à l'affichage

    static Graphics G(Bitmap b)
    {
        var g = Graphics.FromImage(b);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
        g.PixelOffsetMode = PixelOffsetMode.HighQuality;
        g.TextRenderingHint = TextRenderingHint.AntiAliasGridFit;
        return g;
    }

    static Color C(int r, int g, int b, int a = 255) { return Color.FromArgb(a, r, g, b); }

    static void Vertical(Graphics g, RectangleF r, params object[] stops)
    {
        using (var br = new LinearGradientBrush(new RectangleF(r.X, r.Y - 1, r.Width, r.Height + 2), Color.Black, Color.Black, 90f))
        {
            var cb = new ColorBlend(stops.Length / 2);
            for (int i = 0; i < stops.Length / 2; i++) { cb.Positions[i] = Convert.ToSingle(stops[2 * i]); cb.Colors[i] = (Color)stops[2 * i + 1]; }
            br.InterpolationColors = cb;
            g.FillRectangle(br, r);
        }
    }

    static void Glow(Graphics g, float cx, float cy, float rad, Color c)
    {
        using (var p = new GraphicsPath())
        {
            p.AddEllipse(cx - rad, cy - rad, rad * 2, rad * 2);
            using (var br = new PathGradientBrush(p) { CenterColor = c, SurroundColors = new[] { Color.FromArgb(0, c) } })
                g.FillPath(br, p);
        }
    }

    // île : contour irrégulier à partir d'un cercle bruité
    static GraphicsPath Island(Random rnd, float cx, float cy, float rx, float ry)
    {
        int n = 14;
        var pts = new PointF[n];
        for (int i = 0; i < n; i++)
        {
            double a = i * 2 * Math.PI / n, k = 0.72 + rnd.NextDouble() * 0.42;
            pts[i] = new PointF(cx + (float)(Math.Cos(a) * rx * k), cy + (float)(Math.Sin(a) * ry * k));
        }
        var p = new GraphicsPath();
        p.AddClosedCurve(pts, 0.55f);
        return p;
    }

    static void CompassRose(Graphics g, float cx, float cy, float r, Color line, Color fillA, Color fillB)
    {
        using (var pen = new Pen(line, 2.2f))
        {
            g.DrawEllipse(pen, cx - r, cy - r, 2 * r, 2 * r);
            g.DrawEllipse(pen, cx - r * 0.86f, cy - r * 0.86f, 1.72f * r, 1.72f * r);
            for (int i = 0; i < 64; i++)
            {
                double a = i * Math.PI / 32; float k = i % 8 == 0 ? 0.76f : 0.82f;
                g.DrawLine(pen, cx + (float)Math.Cos(a) * r * k, cy + (float)Math.Sin(a) * r * k, cx + (float)Math.Cos(a) * r * 0.86f, cy + (float)Math.Sin(a) * r * 0.86f);
            }
            for (int pass = 0; pass < 2; pass++)
                for (int i = 0; i < 4; i++)
                {
                    double a = i * Math.PI / 2 + (pass == 0 ? Math.PI / 4 : 0) - Math.PI / 2;
                    float len = pass == 0 ? r * 0.5f : r * 0.78f, wid = pass == 0 ? r * 0.09f : r * 0.13f;
                    var tip = new PointF(cx + (float)Math.Cos(a) * len, cy + (float)Math.Sin(a) * len);
                    var l = new PointF(cx + (float)Math.Cos(a - Math.PI / 2) * wid, cy + (float)Math.Sin(a - Math.PI / 2) * wid);
                    var rr = new PointF(cx + (float)Math.Cos(a + Math.PI / 2) * wid, cy + (float)Math.Sin(a + Math.PI / 2) * wid);
                    var c0 = new PointF(cx, cy);
                    using (var b1 = new SolidBrush(fillA)) g.FillPolygon(b1, new[] { c0, l, tip });
                    using (var b2 = new SolidBrush(fillB)) g.FillPolygon(b2, new[] { c0, tip, rr });
                    g.DrawPolygon(pen, new[] { l, tip, rr, c0 });
                }
        }
    }

    static void Numeral(Graphics g, string s, float cx, float cy, float size, Color fill, Color edge, Color shadow)
    {
        using (var p = new GraphicsPath())
        using (var ff = new FontFamily("Georgia"))
        {
            var sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center };
            p.AddString(s, ff, (int)FontStyle.Bold, size, new PointF(cx, cy), sf);
            using (var m = new Matrix()) { m.Translate(0, 10); p.Transform(m); using (var b = new SolidBrush(shadow)) g.FillPath(b, p); m.Reset(); m.Translate(0, -10); p.Transform(m); }
            using (var br = new LinearGradientBrush(p.GetBounds(), Color.White, fill, 90f)) g.FillPath(br, p);
            using (var pen = new Pen(edge, 7f) { LineJoin = LineJoin.Round }) g.DrawPath(pen, p);
        }
    }

    static Bitmap Chart(int ep)
    {
        var b = new Bitmap(W, H);
        using (var g = G(b))
        {
            bool one = ep == 1;
            // eaux : UC1 bleu lagon profond, UC2 pourpre de crépuscule
            if (one) Vertical(g, new RectangleF(0, 0, W, H), 0f, C(18, 92, 128), 0.55f, C(10, 52, 88), 1f, C(5, 22, 44));
            else Vertical(g, new RectangleF(0, 0, W, H), 0f, C(5, 18, 40), 0.45f, C(70, 26, 52), 1f, C(150, 52, 36));
            Glow(g, W * 0.5f, one ? H * 0.32f : H * 0.68f, 520, one ? C(80, 200, 220, 90) : C(255, 150, 60, 80));

            // quadrillage de latitude / longitude
            using (var pen = new Pen(C(255, 255, 255, 22), 2f))
            {
                for (int x = 60; x < W; x += 120) g.DrawLine(pen, x, 0, x, H);
                for (int y = 47; y < H; y += 120) g.DrawLine(pen, 0, y, W, y);
            }
            // cadre de carte gradué
            using (var pen = new Pen(C(240, 200, 120, 120), 3f)) g.DrawRectangle(pen, 22, 22, W - 44, H - 44);
            using (var pen = new Pen(C(240, 200, 120, 120), 3f))
                for (int x = 22; x < W - 22; x += 30) g.DrawLine(pen, x, 22, x, (x / 30) % 2 == 0 ? 36 : 30);

            var rnd = new Random(one ? 11 : 27);
            Color sand = one ? C(226, 196, 132) : C(214, 150, 96), grass = one ? C(70, 150, 96) : C(120, 70, 60);
            float artTop = one ? 0 : 284, artBot = one ? H - 284 : H;
            var isl = one
                ? new[] { new RectangleF(130, 110, 90, 60), new RectangleF(590, 290, 100, 66), new RectangleF(160, 650, 120, 70), new RectangleF(560, 640, 76, 50) }
                : new[] { new RectangleF(140, 480, 96, 62), new RectangleF(580, 470, 100, 64), new RectangleF(170, 930, 120, 64), new RectangleF(560, 920, 80, 52) };
            // route en pointillés entre les îles
            using (var pen = new Pen(C(255, 236, 190, 200), 4f) { DashStyle = DashStyle.Dash, DashPattern = new[] { 2.5f, 2f } })
            {
                var pts = new PointF[isl.Length];
                for (int i = 0; i < isl.Length; i++) pts[i] = new PointF(isl[i].X, isl[i].Y);
                g.DrawCurve(pen, pts, 0.6f);
            }
            foreach (var r in isl)
            {
                using (var p = Island(rnd, r.X, r.Y, r.Width, r.Height))
                {
                    using (var shallow = new Pen(C(140, 230, 230, 60), 26f)) g.DrawPath(shallow, p);
                    using (var bs = new SolidBrush(sand)) g.FillPath(bs, p);
                    using (var inner = Island(rnd, r.X, r.Y - 4, r.Width * 0.62f, r.Height * 0.55f))
                    using (var bg = new SolidBrush(grass)) g.FillPath(bg, inner);
                    using (var edge = new Pen(C(60, 40, 20, 150), 2.5f)) g.DrawPath(edge, p);
                }
            }
            // croix du trésor sur la dernière île
            var t = isl[isl.Length - 1];
            using (var pen = new Pen(C(200, 30, 30), 9f) { StartCap = LineCap.Round, EndCap = LineCap.Round })
            {
                g.DrawLine(pen, t.X - 18, t.Y - 18, t.X + 18, t.Y + 18);
                g.DrawLine(pen, t.X + 18, t.Y - 18, t.X - 18, t.Y + 18);
            }
            CompassRose(g, one ? 600 : 110, one ? 110 : 700, 92, C(250, 225, 170, 210), C(250, 225, 170, 220), C(120, 90, 50, 220));

            float numY = one ? 330 : 600;
            Numeral(g, ep.ToString(), W * 0.5f, numY, 360, one ? C(255, 214, 90) : C(255, 170, 70), C(70, 35, 10), C(0, 0, 0, 110));
        }
        return b;
    }

    static void Save(Bitmap big, string path, int w, int h)
    {
        using (var small = new Bitmap(w, h))
        {
            using (var g = G(small)) g.DrawImage(big, 0, 0, w, h);
            small.Save(path, ImageFormat.Png);
        }
        big.Dispose();
    }

    static void Main(string[] a)
    {
        Save(Chart(1), a[0] + "\\chart1.png", 360, 507);
        Save(Chart(2), a[0] + "\\chart2.png", 360, 507);
    }
}
