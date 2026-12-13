Add-Type -AssemblyName System.Drawing

$csharp = @"
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

public static class HkFontGen {
    public static string Generate(string fontPath, string outCPath, string outHPath) {
        var cp950 = Encoding.GetEncoding(950);

        var codepoints = new SortedSet<int>();
        // 1. ASCII printable 0x20..0x7E
        for (int cp = 0x20; cp <= 0x7E; cp++) codepoints.Add(cp);

        // 2. Symbols & punctuation
        int[] extraCps = { 0x00B0, 0x00B7, 0x2022, 0x2026, 0x3001, 0x3002, 0xFF08, 0xFF09, 0xFF0C, 0xFF1A };
        foreach (int cp in extraCps) codepoints.Add(cp);

        // 3. Big5 Level-1 Traditional Chinese common characters (CP950 0xA4..0xC6)
        for (int b1 = 0xA4; b1 <= 0xC6; b1++) {
            for (int b2 = 0x40; b2 <= 0xFE; b2++) {
                if (b2 >= 0x7F && b2 <= 0xA0) continue;
                if (b1 == 0xC6 && b2 > 0x7E) continue;
                byte[] buf = { (byte)b1, (byte)b2 };
                string s = cp950.GetString(buf);
                if (!string.IsNullOrEmpty(s)) {
                    int cp = char.ConvertToUtf32(s, 0);
                    if (cp >= 0x4E00 && cp <= 0x9FFF) {
                        codepoints.Add(cp);
                    }
                }
            }
        }

        // 4. Explicit HK districts, streets, tunnels & MotoNav UI vocabulary
        string hkWords =
            "彌敦磡漆咸荃錦邨湧埗鰂灣鑼銅尖旺油麻佐紅觀塘沙田屯元朗大埔粉嶺西貢鴨脷洲江西堅尼地城" +
            "中環金鐘灣仔北角太古筲箕灣柴灣杏花黃竹坑香港仔薄扶林西營盤上環長沙灣荔枝角美孚青衣葵涌" +
            "葵芳東涌機場赤鱲角將軍澳調景嶺坑口寶琳康城牛頭角九龍灣彩虹鑽石山黃大仙樂富九龍塘石硤尾" +
            "深水埗太子何文田土瓜灣啟德馬鞍山大圍火炭大學上水天水圍流浮山屏山錦田八鄉石崗大帽山鹿頸" +
            "新娘潭石澳赤柱淺水灣深水灣山頂公主道窩打老道獅子山大老山城門吐露港呈祥道龍翔道繞道走廊" +
            "隧道大橋出口公路街道巷里邨屋苑廣場碼頭傾角與電池藍牙示範鎖定快相剩分米公里充電中未接鋰" +
            "純亮度關機地圖最高左傾右傾直立點重設已充滿供電中準備出發到達前轉入靠左靠右線";
        foreach (char ch in hkWords) {
            codepoints.Add((int)ch);
        }

        var asciiCps = new List<int>();
        var sparseCps = new List<int>();
        foreach (int cp in codepoints) {
            if (cp >= 0x20 && cp <= 0x7E) asciiCps.Add(cp);
            else if (cp >= 0x00B0 && cp <= 0xFFFF) sparseCps.Add(cp);
        }

        var pfc = new PrivateFontCollection();
        pfc.AddFontFile(fontPath);
        FontFamily ff = pfc.Families[0];

        const int LINE_HEIGHT = 18;
        const int BASE_LINE = 3; // baseline offset from bottom

        const int CW = 32;
        const int CH = 32;
        const int OX = 4;
        const int OY = 4;

        var bitmapBytes = new List<byte>();
        var dscLines = new List<string>();
        // glyph_id 0 is reserved empty glyph
        dscLines.Add("    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},");

        var allGlyphs = new List<int>();
        allGlyphs.AddRange(asciiCps);
        allGlyphs.AddRange(sparseCps);

        using (var font = new Font(ff, 12.2f, FontStyle.Bold, GraphicsUnit.Point))
        using (var bmp = new Bitmap(CW, CH, PixelFormat.Format32bppArgb))
        using (var g = Graphics.FromImage(bmp))
        using (var sf = (StringFormat)StringFormat.GenericTypographic.Clone()) {
            sf.FormatFlags |= StringFormatFlags.MeasureTrailingSpaces | StringFormatFlags.NoWrap;
            g.TextRenderingHint = TextRenderingHint.AntiAliasGridFit;
            g.SmoothingMode = SmoothingMode.HighQuality;

            // Calibrate exact baseline Y from uppercase 'A'
            int renderBaselineY = OY + 14;
            g.Clear(Color.Black);
            g.DrawString("A", font, Brushes.White, OX, OY, sf);
            for (int y = CH - 1; y >= 0; y--) {
                bool found = false;
                for (int x = 0; x < CW; x++) {
                    if (bmp.GetPixel(x, y).R >= 64) { renderBaselineY = y; found = true; break; }
                }
                if (found) break;
            }

            foreach (int cp in allGlyphs) {
                string s = char.ConvertFromUtf32(cp);
                g.Clear(Color.Black);
                g.DrawString(s, font, Brushes.White, OX, OY, sf);

                SizeF sz = g.MeasureString(s, font, 100, sf);
                int advPx = (cp == 0x20) ? 5 : Math.Max(4, Math.Min(20, (int)Math.Ceiling(sz.Width)));

                int minX = CW, maxX = -1, minY = CH, maxY = -1;
                for (int y = 0; y < CH; y++) {
                    for (int x = 0; x < CW; x++) {
                        Color c = bmp.GetPixel(x, y);
                        int lum = c.R; // white on black
                        if (lum >= 32) {
                            if (x < minX) minX = x;
                            if (x > maxX) maxX = x;
                            if (y < minY) minY = y;
                            if (y > maxY) maxY = y;
                        }
                    }
                }

                if (maxX < minX || cp == 0x20) {
                    int bIdx = bitmapBytes.Count;
                    dscLines.Add(string.Format(
                        "    {{.bitmap_index = {0}, .adv_w = {1}, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0}},",
                        bIdx, advPx * 16));
                    continue;
                }

                int bw = maxX - minX + 1;
                int bh = maxY - minY + 1;
                int ofsX = minX - OX;
                int ofsY = renderBaselineY - maxY;

                if (cp >= 0x4E00 && advPx < bw + 1) advPx = bw + 1;

                int bIndex = bitmapBytes.Count;
                byte curByte = 0;
                int bitShift = 6;
                for (int y = minY; y <= maxY; y++) {
                    for (int x = minX; x <= maxX; x++) {
                        int lum = bmp.GetPixel(x, y).R;
                        int q;
                        if (lum >= 192) q = 3;
                        else if (lum >= 115) q = 2;
                        else if (lum >= 48) q = 1;
                        else q = 0;
                        curByte |= (byte)(q << bitShift);
                        bitShift -= 2;
                        if (bitShift < 0) {
                            bitmapBytes.Add(curByte);
                            curByte = 0;
                            bitShift = 6;
                        }
                    }
                }
                if (bitShift != 6) {
                    bitmapBytes.Add(curByte);
                }

                dscLines.Add(string.Format(
                    "    {{.bitmap_index = {0}, .adv_w = {1}, .box_w = {2}, .box_h = {3}, .ofs_x = {4}, .ofs_y = {5}}},",
                    bIndex, advPx * 16, bw, bh, ofsX, ofsY));
            }
        }

        if (bitmapBytes.Count >= 1048575) {
            throw new Exception("Font bitmap exceeds 1MB 20-bit LVGL index limit: " + bitmapBytes.Count);
        }

        // Write font_hk_16.h
        var hb = new StringBuilder();
        hb.AppendLine("#pragma once");
        hb.AppendLine("#include \"lvgl.h\"");
        hb.AppendLine();
        hb.AppendLine("LV_FONT_DECLARE(font_hk_16);");
        File.WriteAllText(outHPath, hb.ToString(), new UTF8Encoding(false));

        // Write font_hk_16.c
        var sb = new StringBuilder(bitmapBytes.Count * 6 + dscLines.Count * 80 + 4096);
        sb.AppendLine("/* Auto-generated by tools/gen_hk_font.ps1 (Microsoft JhengHei Bold, 2bpp, HK Traditional Chinese + ASCII) */");
        sb.AppendLine("#include \"font_hk_16.h\"");
        sb.AppendLine();
        sb.AppendLine("static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {");
        for (int i = 0; i < bitmapBytes.Count; i++) {
            if (i % 16 == 0) sb.Append("    ");
            sb.AppendFormat("0x{0:x2}", bitmapBytes[i]);
            if (i < bitmapBytes.Count - 1) sb.Append(",");
            if (i % 16 == 15 || i == bitmapBytes.Count - 1) sb.AppendLine();
            else sb.Append(" ");
        }
        sb.AppendLine("};");
        sb.AppendLine();
        sb.AppendLine("static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {");
        foreach (string line in dscLines) sb.AppendLine(line);
        sb.AppendLine("};");
        sb.AppendLine();

        int sparseStart = sparseCps[0];
        int sparseMax = sparseCps[sparseCps.Count - 1];
        int sparseRangeLen = sparseMax - sparseStart + 1;
        int sparseGidStart = 1 + asciiCps.Count;

        sb.AppendLine("static const uint16_t unicode_list_1[] = {");
        for (int i = 0; i < sparseCps.Count; i++) {
            if (i % 12 == 0) sb.Append("    ");
            sb.AppendFormat("0x{0:x4}", sparseCps[i] - sparseStart);
            if (i < sparseCps.Count - 1) sb.Append(",");
            if (i % 12 == 11 || i == sparseCps.Count - 1) sb.AppendLine();
            else sb.Append(" ");
        }
        sb.AppendLine("};");
        sb.AppendLine();
        sb.AppendLine("static const lv_font_fmt_txt_cmap_t cmaps[] = {");
        sb.AppendLine("    {");
        sb.AppendFormat("        .range_start = {0}, .range_length = {1}, .glyph_id_start = 1,\r\n", 0x20, asciiCps.Count);
        sb.AppendLine("        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY");
        sb.AppendLine("    },");
        sb.AppendLine("    {");
        sb.AppendFormat("        .range_start = {0}, .range_length = {1}, .glyph_id_start = {2},\r\n", sparseStart, sparseRangeLen, sparseGidStart);
        sb.AppendFormat("        .unicode_list = unicode_list_1, .glyph_id_ofs_list = NULL, .list_length = {0}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY\r\n", sparseCps.Count);
        sb.AppendLine("    }");
        sb.AppendLine("};");
        sb.AppendLine();
        sb.AppendLine("static const lv_font_fmt_txt_dsc_t font_dsc = {");
        sb.AppendLine("    .glyph_bitmap = glyph_bitmap,");
        sb.AppendLine("    .glyph_dsc = glyph_dsc,");
        sb.AppendLine("    .cmaps = cmaps,");
        sb.AppendLine("    .kern_dsc = NULL,");
        sb.AppendLine("    .kern_scale = 0,");
        sb.AppendLine("    .cmap_num = 2,");
        sb.AppendLine("    .bpp = 2,");
        sb.AppendLine("    .kern_classes = 0,");
        sb.AppendLine("    .bitmap_format = 0,");
        sb.AppendLine("};");
        sb.AppendLine();
        sb.AppendLine("const lv_font_t font_hk_16 = {");
        sb.AppendLine("    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,");
        sb.AppendLine("    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,");
        sb.AppendFormat("    .line_height = {0},\r\n", LINE_HEIGHT);
        sb.AppendFormat("    .base_line = {0},\r\n", BASE_LINE);
        sb.AppendLine("    .subpx = LV_FONT_SUBPX_NONE,");
        sb.AppendLine("    .underline_position = -1,");
        sb.AppendLine("    .underline_thickness = 1,");
        sb.AppendLine("    .dsc = &font_dsc,");
        sb.AppendLine("};");

        File.WriteAllText(outCPath, sb.ToString(), new UTF8Encoding(false));
        return string.Format("Glyphs={0} (ASCII={1}, HK={2}), BitmapBytes={3}",
                             allGlyphs.Count, asciiCps.Count, sparseCps.Count, bitmapBytes.Count);
    }
}
"@

Add-Type -TypeDefinition $csharp -ReferencedAssemblies System.Drawing
$fontFile = "C:\Windows\Fonts\msjhbd.ttc"
$outC = "c:\Users\alpha\Desktop\esp32\esp32-s3-moto-nav\firmware\main\font_hk_16.c"
$outH = "c:\Users\alpha\Desktop\esp32\esp32-s3-moto-nav\firmware\main\font_hk_16.h"
$res = [HkFontGen]::Generate($fontFile, $outC, $outH)
Write-Output $res
