using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

namespace WuWaVR.Manager
{
    // The player's shortcuts in the VR mod's settings file (config.txt, "key=value" lines), for the Controls page. The mod
    // owns that file: the page changes only its own lines, only while the game is closed, and by the mod's own rules
    // (mod/uevr/src/utility/WuWaSettingsFile.hpp and WuWaShortcutKeys.hpp):
    //  - every other line stays, byte for byte, also the ones nobody here knows
    //  - the new file is written whole and swapped in, in one step; the one before it stays as config.txt.bak
    //  - a missing, empty or read-only file is the player's wish or a fault: it is never written
    //  - every shortcut keeps a button of its own; one that is in use swaps
    public static class ShortcutFile
    {
        // One character per byte, there and back: whatever is in the other lines comes out as it went in.
        static readonly Encoding Bytes = Encoding.GetEncoding(28591);
        const string ByteOrderMark = "\u00EF\u00BB\u00BF";

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        static extern bool MoveFileExW(string from, string to, uint flags);
        const uint ReplaceExisting = 1, WriteThrough = 8;

        // Null: no settings there (the file is missing or has none in it).
        public static Dictionary<string, string> Read(string path)
        {
            if (!File.Exists(path)) return null;
            var values = Settings(ReadText(path)).ToDictionary(line => line.Key, line => line.Value);
            return values.Count == 0 ? null : values;
        }

        // The buttons the shortcuts in this list are on, as the mod would read them.
        public static int[] Places(Dictionary<string, string> settings, IList<ShortcutInfo> shortcuts, int places)
        {
            var values = shortcuts.Select(shortcut => Place(settings, shortcut.key, shortcut.standard, places)).ToArray();
            return Repair(values, shortcuts.Select(shortcut => shortcut.standard).ToArray(), places);
        }

        // One choice of the mod: no number is its default, a number past the end its last one (ModCombo::value).
        public static int Place(Dictionary<string, string> settings, string key, int standard, int places)
        {
            string value; int place;
            return settings != null && settings.TryGetValue(key, out value) &&
                int.TryParse(value.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out place) ? Math.Max(0, Math.Min(places - 1, place)) : standard;
        }

        // First come, first served; the others go to their own place as shipped, or to the first free one.
        public static int[] Repair(int[] values, int[] standard, int places)
        {
            var good = (int[])values.Clone();
            for (int i = 0; i < good.Length; i++)
                if (good[i] < 0 || good[i] >= places || good.Take(i).Contains(good[i])) good[i] = -1;
            for (int i = 0; i < good.Length; i++) if (good[i] < 0 && !good.Contains(standard[i])) good[i] = standard[i];
            for (int i = 0; i < good.Length; i++)
                for (int place = 0; good[i] < 0 && place < places; place++) if (!good.Contains(place)) good[i] = place;
            return good;
        }

        // The shortcut `one` on this button; the shortcut that had it gets the button that is now free.
        public static int[] Swap(int[] now, int one, int place)
        {
            var next = (int[])now.Clone();
            int other = Array.IndexOf(now, place);
            if (other >= 0) next[other] = now[one];
            next[one] = place;
            return next;
        }

        public static void Write(string path, IDictionary<string, int> values)
        {
            if ((File.GetAttributes(path) & FileAttributes.ReadOnly) != 0) throw new UnauthorizedAccessException(path);
            string text = ReadText(path);
            if (!Settings(text).Any()) throw new InvalidDataException(path);
            var left = values.ToDictionary(value => value.Key, value => value.Value.ToString(CultureInfo.InvariantCulture));
            var known = new Dictionary<string, string>(left);
            var lines = text.Split('\n');
            for (int i = 0; i < lines.Length; i++)
            {
                int at = lines[i].IndexOf('=');
                if (at <= 0) continue;
                string key = lines[i].Substring(0, at), value;
                if (i == 0 && key.StartsWith(ByteOrderMark, StringComparison.Ordinal)) key = key.Substring(3);
                if (!known.TryGetValue(key, out value)) continue;
                lines[i] = lines[i].Substring(0, at + 1) + value + (lines[i].EndsWith("\r", StringComparison.Ordinal) ? "\r" : "");
                left.Remove(key); // the same line twice: the mod reads the last one, so both are changed
            }
            string next = String.Join("\n", lines);
            if (left.Count != 0 && !next.EndsWith("\n", StringComparison.Ordinal)) next += "\r\n";
            foreach (var value in left) next += value.Key + "=" + value.Value + "\r\n";
            if (next == text) return;

            string temporary = path + ".new", kept = path + ".bak";
            using (var stream = new FileStream(temporary, FileMode.Create, FileAccess.Write, FileShare.None))
            {
                var data = Bytes.GetBytes(next); stream.Write(data, 0, data.Length); stream.Flush(true);
            }
            if (File.Exists(kept)) File.SetAttributes(kept, FileAttributes.Normal);
            File.Copy(path, kept, true);
            // Not File.Replace: it renames twice, and stopped in between it leaves no config.txt at all.
            for (int attempt = 0; ; attempt++)
            {
                if (MoveFileExW(temporary, path, ReplaceExisting | WriteThrough)) return;
                int error = Marshal.GetLastWin32Error();
                if (attempt >= 20 || (error != 32 && error != 5)) // another program may be reading it for a moment
                {
                    File.Delete(temporary);
                    throw new IOException(new System.ComponentModel.Win32Exception(error).Message);
                }
                Thread.Sleep(20);
            }
        }

        static string ReadText(string path)
        {
            using (var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (var data = new MemoryStream()) { stream.CopyTo(data); return Bytes.GetString(data.ToArray()); }
        }

        // The last of two lines with the same key counts, as in the mod.
        static IEnumerable<KeyValuePair<string, string>> Settings(string text)
        {
            if (text.StartsWith(ByteOrderMark, StringComparison.Ordinal)) text = text.Substring(3);
            var values = new Dictionary<string, string>();
            foreach (string raw in text.Split('\n'))
            {
                string line = raw.TrimEnd('\r'); int at = line.IndexOf('=');
                if (at > 0 && at + 1 < line.Length) values[line.Substring(0, at)] = line.Substring(at + 1);
            }
            return values;
        }
    }

    // One language's Controls page, written from the mod's own sources by dev/launcher-controls.py.
    public sealed class ShortcutInfo { public string key, name, help; public int standard; }
    public sealed class SettingInfo { public string page, name, help; }
    public sealed class FixedRow { public string keys, does, when; }
    public sealed class FixedGroup { public string device, title; public List<FixedRow> rows; }
    public sealed class AdviceTopic { public string title, about, intro; public List<SettingInfo> settings; }
    public sealed class ControlsGuide
    {
        public List<ShortcutInfo> pad, keyboard;
        public string keys, vrKey;
        public List<string> buttons, vrKeys;
        public List<FixedGroup> @fixed;
        public List<SettingInfo> first;
        public List<AdviceTopic> topics;

        public static ControlsGuide For(string language)
        {
            var assembly = System.Reflection.Assembly.GetExecutingAssembly();
            using (var stream = assembly.GetManifestResourceStream("menu." + language + ".json"))
            using (var reader = new StreamReader(stream)) return Json.Read<ControlsGuide>(reader.ReadToEnd());
        }
        public IList<ShortcutInfo> Shortcuts(bool ofKeyboard) { return ofKeyboard ? keyboard : pad; }
        public int Places(bool ofKeyboard) { return ofKeyboard ? keys.Length : buttons.Count; }
        public string Shown(bool ofKeyboard, int place) { return ofKeyboard ? vrKey + " + " + keys[place] : "L3 + " + buttons[place]; }
    }
}
