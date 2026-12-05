using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;

// The launcher's window onto the renderer's tuning files:
//   vr_tuned.ini  the player's saved default (Ctrl+B writes it, F7 restores it)
//   vr_state.ini  the CURRENT values, written by the renderer so the sliders follow the hotkeys
static class TunedFile
{
    static string Key(string path, string key)
    {
        try
        {
            if (File.Exists(path))
                foreach (var line in File.ReadAllLines(path))
                {
                    int eq = line.IndexOf('=');
                    if (eq > 0 && line.Substring(0, eq).Trim() == key) return line.Substring(eq + 1).Trim();
                }
        }
        catch { }
        return "";
    }

    public static string Read(string root, string key, string fallback)
    {
        var value = Key(Path.Combine(root, "vr_tuned.ini"), key);
        return value.Length > 0 ? value : fallback;
    }

    public static string ReadState(string root, string key, string fallback)
    {
        var value = Key(Path.Combine(root, "vr_state.ini"), key);
        return value.Length > 0 ? value : fallback;
    }

    static double Parse(string text, double fallback)
    {
        double value;
        return double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out value)
            ? value : fallback;
    }

    public static double Number(string root, string key, double fallback)
    {
        return Parse(Read(root, key, ""), fallback);
    }

    public static double StateNumber(string root, string key, double fallback)
    {
        return Parse(ReadState(root, key, ""), fallback);
    }

    public static void Write(string root, string key, string value)
    {
        try
        {
            var path = Path.Combine(root, "vr_tuned.ini");
            var lines = File.Exists(path) ? new List<string>(File.ReadAllLines(path)) : new List<string>();
            int found = -1;
            for (int i = 0; i < lines.Count; i++)
            {
                int eq = lines[i].IndexOf('=');
                if (eq > 0 && lines[i].Substring(0, eq).Trim() == key) { found = i; break; }
            }
            var text = key + " = " + value;
            if (found >= 0) lines[found] = text; else lines.Add(text);
            File.WriteAllLines(path, lines);
        }
        catch { }
    }
}
