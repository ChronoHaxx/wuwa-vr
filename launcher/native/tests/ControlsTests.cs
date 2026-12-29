using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using WuWaVR.Manager;

// The Controls page (4.0.0): the lists, changing a shortcut, and above all what must never happen to the player's settings.
public static partial class WindowTests
{
    static readonly Encoding Raw = Encoding.GetEncoding(28591);

    // A settings file as players have it: Windows line ends, a line nobody here knows, letters outside ASCII, no shortcuts yet.
    static readonly byte[] PlayerSettings = Raw.GetBytes("Frontend_RequestedRuntime=openxr\r\nVR_WorldScale=1.250000\r\n; a note\r\nSome_NewerSetting=kept\r\n" +
        "WuWa_MicName=").Concat(Encoding.UTF8.GetBytes("Mikrofon Übergröße 麦克风")).Concat(Raw.GetBytes("\r\nVR_EnableGUI=true\r\n")).ToArray();

    static readonly string TestLock = @"Local\WuWaTest-" + Guid.NewGuid().ToString("N");

    static string ShortcutSettings(Fixture f, byte[] content)
    {
        string folder = Path.Combine(f.Folder, "profile"), file = Path.Combine(folder, "config.txt");
        Directory.CreateDirectory(folder);
        if (content != null) File.WriteAllBytes(file, content);
        Set(f.Window, "settingsFolderOverride", new Func<string>(() => folder));
        Set(f.Window, "gameOpenOverride", new Func<bool>(() => false));
        // The real lock belongs to the whole PC: a version switch elsewhere at this moment would (rightly) refuse a change here.
        if (Field<string>(f.Window, "switchLock") != TestLock) Check(Field<string>(f.Window, "switchLock") == @"Local\WuWaVRBuildProfileSwitch", "the page and the version switch do not share a lock");
        Set(f.Window, "switchLock", TestLock);
        return file;
    }
    static void InUse(Fixture f)
    {
        f.Http.Status["selected"] = f.B.release.buildId; f.Http.Status["selectionMatches"] = true; f.Http.Status["injectorRunning"] = false;
        Connect(f.Window);
    }
    static List<ComboBox> Choices(MainWindow w)
    {
        return Tree(Field<StackPanel>(w, "controlsList")).OfType<ComboBox>().ToList();
    }
    static string Chosen(MainWindow w, string name)
    { return Convert.ToString(Choices(w).Single(choice => System.Windows.Automation.AutomationProperties.GetName(choice) == name).SelectedItem); }
    static void Pick(MainWindow w, string name, string wanted)
    {
        var choice = Choices(w).Single(one => System.Windows.Automation.AutomationProperties.GetName(one) == name);
        Check(choice.IsEnabled, name + " cannot be changed"); choice.SelectedItem = wanted; Drain();
    }
    static void PressPage(MainWindow w, string tag)
    {
        var button = Tree(Field<ScrollViewer>(w, "controlsPage")).OfType<Button>().Single(one => Convert.ToString(one.Tag) == tag);
        Check(button.IsEnabled && button.Visibility == Visibility.Visible, tag + " cannot be used");
        button.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent)); Drain();
    }
    static string Note(MainWindow w) { var note = Field<TextBlock>(w, "controlsNote"); return note.Visibility == Visibility.Visible ? note.Text : ""; }
    static string Words(MainWindow w) { return String.Join("\n", Tree(Field<StackPanel>(w, "controlsList")).OfType<TextBlock>().Select(one => new System.Windows.Documents.TextRange(one.ContentStart, one.ContentEnd).Text)); }
    static Dictionary<string, string> Lines(string file)
    { return Raw.GetString(File.ReadAllBytes(file)).Split('\n').Select(line => line.TrimEnd('\r')).Where(line => line.Contains("=")).ToDictionary(line => line.Split('=')[0], line => line.Substring(line.IndexOf('=') + 1)); }

    // Anything a player can do on the page, in any order, with the VR menu changing the same file in between. After every step
    // each line that is no shortcut is byte for byte what it was, every shortcut has a place of its own, and the page shows the file.
    static void RandomUse(string root, int seed, int steps)
    {
        using (var f = new Fixture(root, movesShortcuts: true))
        {
            var w = f.Window; string file = ShortcutSettings(f, PlayerSettings); InUse(f); Click(w, Button(w, "controls"));
            var random = new Random(seed); var clock = DateTime.UtcNow; bool keyboard = false, open = true; int saved = 0, inVr = 0; string did = "";
            Func<string, bool> shortcut = line => line.StartsWith("WuWaControls_Pad", StringComparison.Ordinal) || line.StartsWith("WuWaControls_Key", StringComparison.Ordinal);
            Func<string> others = () => String.Join("\n", Raw.GetString(File.ReadAllBytes(file)).Split('\n').Where(line => !shortcut(line)));
            Func<string, int[]> places = start => Raw.GetString(File.ReadAllBytes(file)).Split('\n').Where(line => line.StartsWith(start, StringComparison.Ordinal))
                .Select(line => Int32.Parse(line.Substring(line.IndexOf('=') + 1).TrimEnd('\r'))).ToArray();
            // The last line of the player's file has its line end already, so the first save only adds lines.
            string rest = others();
            for (int step = 0; step < steps; step++)
            {
                var before = File.ReadAllBytes(file); int[] pad = places("WuWaControls_Pad"), keys = places("WuWaControls_Key"); int what = random.Next(100);
                var shown = open ? Choices(w) : new List<ComboBox>();
                Func<int[], int[], bool> knows = (inPad, inKeys) => inPad.Length == 0 || Field<int[]>(w, "padPlaces").SequenceEqual(inPad) && Field<int[]>(w, "keyPlaces").SequenceEqual(inKeys);
                bool unseen = open && !knows(pad, keys);
                if (what < 55 && shown.Count > 0)
                {
                    var one = shown[random.Next(shown.Count)]; int place = random.Next(one.Items.Count); did = "pick " + place;
                    if (random.Next(3) == 0) { one.IsDropDownOpen = true; one.IsDropDownOpen = false; }
                    one.SelectedIndex = place; Drain();
                }
                else if (what < 65 && open)
                {
                    did = "undo";
                    var undo = Tree(Field<ScrollViewer>(w, "controlsPage")).OfType<Button>().FirstOrDefault(one => Convert.ToString(one.Tag) == "controlsUndo");
                    if (undo != null && undo.IsEnabled && undo.Visibility == Visibility.Visible) PressPage(w, "controlsUndo");
                }
                else if (what < 69 && open)
                {
                    did = "reset";
                    var reset = Tree(Field<ScrollViewer>(w, "controlsPage")).OfType<Button>().FirstOrDefault(one => Convert.ToString(one.Tag) == "controlsReset");
                    if (reset != null && reset.IsEnabled && reset.Visibility == Visibility.Visible) PressPage(w, "controlsReset");
                }
                else if (what < 77 && open) { keyboard = !keyboard; did = "other list"; PressPage(w, keyboard ? "controlsTab:keyboard" : "controlsTab:pad"); }
                else if (what < 83 && open) { did = "search"; Field<TextBox>(w, "controlsSearch").Text = Field<TextBox>(w, "controlsSearch").Text != "" ? "" : new[] { "cam", "screen", "zzzz" }[random.Next(3)]; Drain(); }
                else if (what < 87 || !open && what < 60) { did = open ? "leave" : "come back"; Click(w, Button(w, open ? "controlsBack" : "controls")); open = !open; }
                else
                {
                    // In VR: two shortcuts swap there and a setting changes; the mod writes its own file.
                    did = "in VR"; var text = Raw.GetString(before); inVr++;
                    if (pad.Length == 9)
                    {
                        var lines = text.Split('\n'); string start = random.Next(2) == 0 ? "WuWaControls_Pad" : "WuWaControls_Key";
                        var at = Enumerable.Range(0, lines.Length).Where(i => lines[i].StartsWith(start, StringComparison.Ordinal)).ToArray(); int x = at[random.Next(at.Length)], y = at[random.Next(at.Length)];
                        string vx = lines[x].Substring(lines[x].IndexOf('=')), vy = lines[y].Substring(lines[y].IndexOf('='));
                        lines[x] = lines[x].Substring(0, lines[x].IndexOf('=')) + vy; if (x != y) lines[y] = lines[y].Substring(0, lines[y].IndexOf('=')) + vx; text = String.Join("\n", lines);
                    }
                    text = System.Text.RegularExpressions.Regex.Replace(text, "VR_WorldScale=[0-9.]+", "VR_WorldScale=" + (1 + random.Next(900) / 1000.0).ToString("0.000000", System.Globalization.CultureInfo.InvariantCulture));
                    File.WriteAllBytes(file, Raw.GetBytes(text)); clock = clock.AddSeconds(30); File.SetLastWriteTimeUtc(file, clock); rest = others(); before = File.ReadAllBytes(file); pad = places("WuWaControls_Pad"); keys = places("WuWaControls_Key");
                }
                string where = " (seed " + seed + ", step " + step + ", " + did + ")";
                Check(others() == rest, "another setting changed" + where);
                int[] nowPad = places("WuWaControls_Pad"), nowKeys = places("WuWaControls_Key");
                Check(nowPad.Length == 0 && nowKeys.Length == 0 || nowPad.Length == 9 && nowKeys.Length == 15, "a shortcut's line is missing or twice" + where);
                Check(nowPad.Distinct().Count() == nowPad.Length && nowKeys.Distinct().Count() == nowKeys.Length && nowPad.All(v => v >= 0 && v < 9), "two shortcuts on one place" + where);
                Check(!open || did == "in VR" || !did.StartsWith("search") && did != "come back" && did != "other list" || knows(nowPad, nowKeys), "the page did not read the file again" + where);
                bool wrote = !File.ReadAllBytes(file).SequenceEqual(before);
                Check(!wrote || !unseen, "written before the page had shown what changed in VR" + where);
                if (wrote)
                {
                    saved++; clock = clock.AddSeconds(30); // the page has read this one: the next time anybody writes is later
                    Check(did.StartsWith("pick") || did == "undo" || did == "reset", "written without being asked" + where);
                    if (pad.Length == 9 && open && Field<TextBox>(w, "controlsSearch").Text == "") Check(keyboard ? nowPad.SequenceEqual(pad) : nowKeys.SequenceEqual(keys), "the other list changed" + where);
                }
                if (open && knows(nowPad, nowKeys) && Field<TextBox>(w, "controlsSearch").Text == "" && nowPad.Length == 9)
                    Check(Choices(w).Select(one => one.SelectedIndex).SequenceEqual(keyboard ? nowKeys : nowPad), "the page does not show the file" + where);
            }
            Check(saved > steps / 8 && inVr > steps / 20, "the random use did too little: " + saved + " saved, " + inVr + " in VR");
        }
    }

    public static void RunControls(string root)
    {
        // The swap rules are the mod's own (WuWaShortcutKeys.hpp, dev/test_shortcut_keys.cpp).
        var standard = Enumerable.Range(0, 9).ToArray(); var random = new Random(40);
        Check(ShortcutFile.Repair(new[] { 1, 1, 2, 3, 4, 5, 6, 7, 8 }, standard, 9).SequenceEqual(new[] { 1, 0, 2, 3, 4, 5, 6, 7, 8 }), "two shortcuts on one button");
        Check(ShortcutFile.Repair(new[] { -5, 99, 2, 3, 4, 5, 6, 7, 8 }, standard, 9).SequenceEqual(standard), "a button that does not exist");
        for (int round = 0; round < 20000; round++)
        {
            var values = standard.Select(i => random.Next(-2, 12)).ToArray();
            var good = ShortcutFile.Repair(values, standard, 9);
            Check(good.OrderBy(v => v).SequenceEqual(standard), "a repair lost a shortcut");
            good = ShortcutFile.Swap(good, random.Next(9), random.Next(9));
            Check(good.OrderBy(v => v).SequenceEqual(standard), "a swap lost a shortcut");
        }

        using (var f = new Fixture(root, movesShortcuts: true))
        {
            var w = f.Window; string file = ShortcutSettings(f, PlayerSettings); InUse(f);
            Check(File.ReadAllBytes(file).SequenceEqual(PlayerSettings), "starting the launcher touched the settings");
            Click(w, Button(w, "controls"));
            Check(Field<ContentControl>(w, "pageHost").Content == Field<ScrollViewer>(w, "controlsPage") && Choices(w).Count == 9 && Note(w) == "", "the Controls page did not open ready: " + Note(w));
            Check(Chosen(w, "Recenter view") == "L3 + A / ✕" && Chosen(w, "Diorama (10×)") == "L3 + RT / R2" && Words(w).Contains("LT + RT → R3") && Words(w).Contains("Camera up / down"),
                "the controller list is not the mod's");
            Check(File.ReadAllBytes(file).SequenceEqual(PlayerSettings), "looking at the page wrote to the settings");

            Pick(w, "Recenter view", "L3 + B / ○");
            Check(Chosen(w, "Recenter view") == "L3 + B / ○" && Chosen(w, "Show / hide game UI") == "L3 + A / ✕", "the two did not swap");
            var after = File.ReadAllBytes(file); var lines = Lines(file);
            Check(after.Take(PlayerSettings.Length).SequenceEqual(PlayerSettings), "another setting was changed or lost");
            Check(lines["WuWaControls_PadRecenter"] == "1" && lines["WuWaControls_PadGameUi"] == "0" && lines["WuWaControls_KeyRecenter"] == "23" && lines["Some_NewerSetting"] == "kept",
                "wrong values: " + lines["WuWaControls_PadRecenter"] + " " + lines["WuWaControls_PadGameUi"] + " " + lines["WuWaControls_KeyRecenter"]);
            Check(File.ReadAllBytes(file + ".bak").SequenceEqual(PlayerSettings) && !File.Exists(file + ".new"), "the settings before the change were not kept");
            Check(Field<TextBlock>(w, "operationText").Text == new Strings()["controlsSaved"], "not told that it is saved");

            PressPage(w, "controlsUndo");
            Check(Chosen(w, "Recenter view") == "L3 + A / ✕" && Lines(file)["WuWaControls_PadRecenter"] == "0", "Undo did not undo");
            PressPage(w, "controlsUndo");
            Check(Lines(file)["WuWaControls_PadRecenter"] == "1", "Undo cannot be undone");
            PressPage(w, "controlsTab:keyboard");
            Check(Choices(w).Count == 15 && Chosen(w, "Freecam") == "VR key + C", "the keyboard list is not the mod's");
            Pick(w, "Freecam", "VR key + Z"); Pick(w, "Screenshot", "VR key + C");
            Check(Lines(file)["WuWaControls_KeyFreecam"] == "29" && Lines(file)["WuWaControls_KeyScreenshot"] == "11" && Lines(file)["WuWaControls_PadRecenter"] == "1", "keyboard changes were not saved beside the controller's");
            Check(Words(w).Contains("(Key left of 1)"), "the VR key is not named");
            PressPage(w, "controlsReset");
            Check(Chosen(w, "Freecam") == "VR key + C" && Lines(file)["WuWaControls_PadRecenter"] == "1", "the keyboard's reset touched the controller");
            PressPage(w, "controlsUndo"); Check(Chosen(w, "Freecam") == "VR key + Z", "a reset cannot be undone");
            Console.WriteLine("PASS CONTROLS a change swaps two shortcuts, is saved at once, keeps every other line, and can be undone");
        }
        using (var f = new Fixture(root, movesShortcuts: true))
        {
            var w = f.Window; string file = ShortcutSettings(f, PlayerSettings); InUse(f); Click(w, Button(w, "controls"));
            // Arrow keys on a closed list pass every button on the way; only the last one swaps.
            var choice = Choices(w)[0]; for (int place = 1; place <= 5; place++) { choice.SelectedIndex = place; Drain(); }
            var lines = Lines(file);
            Check(lines["WuWaControls_PadRecenter"] == "5" && lines["WuWaControls_PadDiorama"] == "0" && Enumerable.Range(1, 4).All(i => Choices(w)[i].SelectedIndex == i), "passing a button moved its shortcut");
            PressPage(w, "controlsUndo"); Check(Choices(w).Select(one => one.SelectedIndex).SequenceEqual(standard), "Undo went back only one step of the way");
            choice.RaiseEvent(new MouseWheelEventArgs(Mouse.PrimaryDevice, 0, -120) { RoutedEvent = UIElement.PreviewMouseWheelEvent }); Drain();
            Check(choice.SelectedIndex == 0, "the mouse wheel changed a shortcut");
            // Changed in the VR menu meanwhile: shown, and never written over.
            Pick(w, "Recenter view", "L3 + B / ○");
            var newer = Raw.GetBytes(Raw.GetString(File.ReadAllBytes(file)).Replace("WuWaControls_PadPinCard=7", "WuWaControls_PadPinCard=8").Replace("WuWaControls_PadAnimation=8", "WuWaControls_PadAnimation=7").Replace("1.250000", "0.900000"));
            File.WriteAllBytes(file, newer); File.SetLastWriteTimeUtc(file, DateTime.UtcNow.AddSeconds(5));
            Choices(w)[2].SelectedIndex = 3; Drain();
            Check(File.ReadAllBytes(file).SequenceEqual(newer) && Choices(w)[7].SelectedIndex == 8 && Choices(w)[2].SelectedIndex == 2 && Field<TextBlock>(w, "operationText").Text == new Strings()["controlsChanged"],
                "newer settings were written over, or not shown");
            Choices(w)[2].SelectedIndex = 3; Drain();
            Check(Lines(file)["WuWaControls_PadMouseMode"] == "3" && Lines(file)["WuWaControls_PadPinCard"] == "8" && Lines(file)["VR_WorldScale"] == "0.900000", "the second try did not start from the newer settings");
            // Changed in the launcher, then in VR while this page was closed (found by the independent reader, 29 Dec 2026): picking
            // the same shortcut again starts from what the player did in VR, and there is no undo back to before it.
            Pick(w, "Recenter view", "L3 + RT / R2"); Click(w, Button(w, "controlsBack"));
            var inVr = Lines(file); var played = Raw.GetString(File.ReadAllBytes(file));
            foreach (var change in new[] { new[] { "PadFixedCamera", "PadFirstPerson" }, new[] { "PadPortal", "PadAnimation" } })
            {
                string a = "WuWaControls_" + change[0] + "=", b = "WuWaControls_" + change[1] + "=", x = inVr[a.TrimEnd('=')], y = inVr[b.TrimEnd('=')];
                played = played.Replace(a + x + "\r", a + y + "\r").Replace(b + y + "\r", b + x + "\r");
            }
            File.WriteAllBytes(file, Raw.GetBytes(played)); File.SetLastWriteTimeUtc(file, DateTime.UtcNow.AddSeconds(20)); inVr = Lines(file);
            Click(w, Button(w, "controls")); Check(Field<int[]>(w, "undoPad") == null, "an undo from before the VR session is still offered");
            Pick(w, "Recenter view", "L3 + A / ✕"); lines = Lines(file);
            Check(lines["WuWaControls_PadRecenter"] == "0" && new[] { "PadFixedCamera", "PadFirstPerson", "PadPortal", "PadAnimation" }.All(name => lines["WuWaControls_" + name] == inVr["WuWaControls_" + name]),
                "shortcuts changed in VR were written over");
            // Each pick from the open list is a choice of its own: just the two swap.
            PressPage(w, "controlsReset"); choice = Choices(w)[0];
            Pick(w, "Recenter view", "L3 + B / ○"); choice.IsDropDownOpen = true; choice.IsDropDownOpen = false; Set(w, "choiceOf", -1); Pick(w, "Recenter view", "L3 + LT / L2"); lines = Lines(file);
            Check(lines["WuWaControls_PadRecenter"] == "4" && lines["WuWaControls_PadPortal"] == "1" && lines["WuWaControls_PadGameUi"] == "0", "a second pick moved more than two");
            Console.WriteLine("PASS CONTROLS stepping through the list, the mouse wheel and changes made in VR lose nothing");
        }
        for (int seed = 1; seed <= 6; seed++) RandomUse(root, seed, 300);
        Console.WriteLine("PASS CONTROLS 1800 random steps, with changes made in VR in between, keep every line and never mix two shortcuts");
        using (var f = new Fixture(root, movesShortcuts: true))
        {
            var w = f.Window; string file = ShortcutSettings(f, PlayerSettings); InUse(f); Click(w, Button(w, "controls")); var texts = new Strings();
            Func<string, bool> Untouched = what => { Check(File.ReadAllBytes(file).SequenceEqual(PlayerSettings) && Choices(w)[0].SelectedIndex == 0, "written although " + what); return true; };
            Set(w, "gameOpenOverride", new Func<bool>(() => true)); Choices(w)[0].SelectedIndex = 1; Drain();
            Untouched("the game had just started"); Check(Field<TextBlock>(w, "operationText").Text == texts["controlsGameOpen"], "no reason given");
            Set(w, "gameOpenOverride", new Func<bool>(() => false));
            f.Http.Status["gameRunning"] = true; Refresh(w); Check(Choices(w).All(one => !one.IsEnabled) && Note(w) == texts["controlsGameOpen"], "shortcuts can be changed while the game is open");
            f.Http.Status["gameRunning"] = false; f.Http.Status["selected"] = f.A.release.buildId; Refresh(w);
            Check(Choices(w).All(one => !one.IsEnabled) && Note(w) == texts["controlsStartOnce"], "another version's settings can be changed");
            f.Http.Status["selected"] = f.B.release.buildId; f.Http.Status["selectionMatches"] = false; Refresh(w); Check(Choices(w).All(one => !one.IsEnabled), "changed before the version is in use");
            f.Http.Status["selectionMatches"] = true; Refresh(w); Check(Choices(w).All(one => one.IsEnabled) && Note(w) == "", "does not come back");
            using (var switching = new System.Threading.ManualResetEventSlim()) using (var done = new System.Threading.ManualResetEventSlim())
            {
                var helper = new System.Threading.Thread(() => { using (var mutex = new System.Threading.Mutex(true, TestLock)) { switching.Set(); done.Wait(10000); mutex.ReleaseMutex(); } });
                helper.Start(); switching.Wait(); Choices(w)[0].SelectedIndex = 1; Drain(); done.Set(); helper.Join(); Untouched("a version switch was running");
            }
            File.SetAttributes(file, FileAttributes.ReadOnly); Choices(w)[0].SelectedIndex = 1; Drain(); File.SetAttributes(file, FileAttributes.Normal);
            Untouched("the file is read-only"); Check(Field<TextBlock>(w, "operationText").Text.StartsWith(texts["controlsNotSaved"]), "a failed save was not reported");
            using (File.Open(file, FileMode.Open, FileAccess.Read, FileShare.Read)) { Choices(w)[0].SelectedIndex = 1; Drain(); }
            Untouched("another program held the file"); Check(!File.Exists(file + ".new"), "left a half-made file behind");
            File.Delete(file); Refresh(w); Check(Note(w) == texts["controlsStartOnce"] && Choices(w).All(one => !one.IsEnabled), "a deleted settings file can be changed");
            Check(!File.Exists(file), "a deleted settings file came back: the game would start with nothing else in it");
            File.WriteAllText(file, ""); Refresh(w); if (Choices(w)[0].IsEnabled) { Choices(w)[0].SelectedIndex = 1; Drain(); }
            Check(new FileInfo(file).Length == 0, "an empty settings file was written");
            Console.WriteLine("PASS CONTROLS never writes while the game or a switch runs, for another version, or into a missing, empty or locked file");
        }
        using (var f = new Fixture(root, movesShortcuts: true))
        {
            var w = f.Window; string file = ShortcutSettings(f, Encoding.ASCII.GetBytes("WuWaControls_PadRecenter=1\nWuWaControls_PadGameUi=1\nWuWaControls_PadPortal=abc\nWuWaControls_PadDiorama=77\nVR_WorldScale=1.0")); InUse(f);
            Click(w, Button(w, "controls"));
            Check(Choices(w).Select(one => one.SelectedIndex).OrderBy(i => i).SequenceEqual(standard) && Choices(w)[0].SelectedIndex == 1 && Choices(w)[1].SelectedIndex == 0, "damaged settings were shown as they are");
            Check(Choices(w)[5].SelectedIndex == 8, "a number past the end is not the last button, as in the mod");
            Pick(w, "Portal window", "L3 + RB / R1");
            Check(Lines(file)["WuWaControls_PadPortal"] == "3" && Lines(file)["WuWaControls_PadGameUi"] == "0" && Lines(file)["VR_WorldScale"] == "1.0", "damaged settings were not put right");
            Console.WriteLine("PASS CONTROLS damaged shortcuts are shown and saved with a button each");
        }
        using (var f = new Fixture(root))
        {
            var w = f.Window; var texts = new Strings(); string file = ShortcutSettings(f, PlayerSettings); InUse(f); Click(w, Button(w, "controls"));
            Check(Choices(w).Count == 9 && Choices(w).All(one => !one.IsEnabled) && Note(w) == texts["controlsOld"], "an older version offers what it cannot do");
            var search = Field<TextBox>(w, "controlsSearch");
            search.Text = "freecam"; Drain(); Check(Choices(w).Count == 1 && Words(w).Contains("Click R3 twice") && Words(w).Contains("Shift / Press Shift twice"), "the search missed the freecam");
            search.Text = "SICK horizon"; Drain(); Check(Choices(w).Count == 0 && !Words(w).Contains("Camera up"), "the search shows what was not asked for");
            search.Text = "sick"; Drain(); Check(Words(w).Contains("Keep the horizon level"), "the search missed a problem");
            search.Text = "qqq"; Drain(); Check(Words(w) == texts["controlsNothing"], "nothing found is not said");
            PressPage(w, "controlsTab:advice"); Check(search.Text == "" && Words(w).Contains(texts["advice1"]) && Words(w).Contains("Render resolution") && Note(w) == "", "the advice is not shown");
            for (int i = 0; i < Strings.Codes.Length; i++)
            {
                Field<ComboBox>(w, "languages").SelectedIndex = i; Drain();
                foreach (string tab in new[] { "pad", "keyboard", "advice" })
                {
                    PressPage(w, "controlsTab:" + tab); int choices = Choices(w).Count;
                    Check(choices == (tab == "pad" ? 9 : tab == "keyboard" ? 15 : 0), Strings.Codes[i] + ": " + tab + " shows " + choices);
                    Check(Choices(w).All(one => one.FlowDirection == FlowDirection.LeftToRight), "button names run backwards in " + Strings.Codes[i]);
                }
                Check(Field<bool>(w, "controlsVisible") && Field<ContentControl>(w, "pageHost").Content == Field<ScrollViewer>(w, "controlsPage"), "changing the language left the page");
            }
            Click(w, Button(w, "controlsBack")); Check(Field<ContentControl>(w, "pageHost").Content == Field<ScrollViewer>(w, "setupPage"), "no way back");
            Check(File.ReadAllBytes(file).SequenceEqual(PlayerSettings) && !File.Exists(file + ".bak"), "looking around wrote to the settings");
            Console.WriteLine("PASS CONTROLS older versions, the search, the advice and all ten languages");
        }
    }
}
