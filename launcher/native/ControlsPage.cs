using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace WuWaVR.Manager
{
    // The Controls page (owner, 29 Dec 2026: "a way to see all keybinds outside the game as well, quick controls cheatsheet
    // with explanations setting recommendations and all the jazz in the launcher as well"): every shortcut with what it does,
    // the ones that can move with the button they are on now, and which settings to try first for what bothers you. The lists
    // come from the mod's own sources (dev/launcher-controls.py), the player's buttons from its settings file (ShortcutFile).
    public sealed partial class MainWindow
    {
        sealed class ShortcutRow { public bool Keyboard; public int Index; public ComboBox Choice; }

        ScrollViewer controlsPage;
        bool controlsVisible;
        string controlsTab = "pad", controlsQuery = "";
        ControlsGuide guide; string guideLanguage;
        StackPanel controlsList; WrapPanel controlsTabs; TextBox controlsSearch; TextBlock controlsNote, controlsHint;
        Button controlsUndo, controlsReset;
        readonly List<ShortcutRow> shortcutRows = new List<ShortcutRow>();
        // Where the shortcuts are, as last read or written; and the file they came from, to see it change.
        int[] padPlaces, keyPlaces; int vrKey = 1;
        string switchLock = @"Local\WuWaVRBuildProfileSwitch"; // WuWaBuildProfiles.ps1 takes the same one; a test has its own
        DateTime shortcutsReadAt; string shortcutsReadFrom; bool noSettings;
        // Moving one shortcut through the list with the arrow keys is one choice: each step starts from before the first.
        int[] beforeChoice; bool choiceOfKeyboard; int choiceOf = -1;
        int[] undoPad, undoKeys;
        Func<bool> gameOpenOverride = null;
        string shortcutPackage; bool shortcutPackageKnows;

        ControlsGuide Guide()
        {
            if (guide == null || guideLanguage != text.Language) { guide = ControlsGuide.For(text.Language); guideLanguage = text.Language; }
            return guide;
        }
        string SettingsFile() { return Path.Combine(SettingsFolder(), "config.txt"); }

        UIElement Controls()
        {
            var panel = new StackPanel();
            panel.Children.Add(PageLink("backToSetup", false, false, "controlsBack"));
            panel.Children.Add(Label(text["controls"], 22));
            controlsTabs = Wrap(ControlsTab("pad", "controlsPad"), ControlsTab("keyboard", "controlsKeyboard"), ControlsTab("advice", "controlsAdvice"));
            controlsTabs.VerticalAlignment = VerticalAlignment.Center;
            controlsSearch = new TextBox { Text = controlsQuery, MinWidth = 190, FontSize = 13, Padding = new Thickness(9, 7, 9, 7), Background = card, Foreground = foreground,
                CaretBrush = foreground, BorderBrush = Color("#344070"), BorderThickness = new Thickness(1), VerticalAlignment = VerticalAlignment.Center };
            AutomationProperties.SetName(controlsSearch, text["controlsSearch"]);
            controlsHint = Label(text["controlsSearch"], 13, muted);
            controlsHint.IsHitTestVisible = false; controlsHint.Margin = new Thickness(12, 0, 8, 0); controlsHint.VerticalAlignment = VerticalAlignment.Center;
            controlsHint.TextWrapping = TextWrapping.NoWrap; controlsHint.TextTrimming = TextTrimming.CharacterEllipsis;
            controlsHint.Visibility = controlsQuery == "" ? Visibility.Visible : Visibility.Collapsed;
            controlsSearch.TextChanged += (s, e) =>
            {
                controlsQuery = controlsSearch.Text.Trim();
                controlsHint.Visibility = controlsSearch.Text == "" ? Visibility.Visible : Visibility.Collapsed;
                ListControls();
            };
            var search = new Grid { Width = 200 }; search.Children.Add(controlsSearch); search.Children.Add(controlsHint);
            var top = new DockPanel { Margin = new Thickness(0, 6, 0, 6) };
            DockPanel.SetDock(search, Dock.Right); top.Children.Add(search); top.Children.Add(controlsTabs);
            panel.Children.Add(top);
            controlsNote = Label("", 12, accent); panel.Children.Add(controlsNote);
            controlsList = new StackPanel(); panel.Children.Add(controlsList);
            if (controlsVisible) ListControls(); // otherwise when the page is opened: its lists and the settings file can wait
            return panel;
        }

        Button ControlsTab(string tab, string key)
        {
            var button = new Button { Content = text[key], Tag = "controlsTab:" + tab, Padding = new Thickness(13, 7, 13, 7), Margin = new Thickness(0, 0, 6, 4), Cursor = Cursors.Hand };
            button.Click += (s, e) => { controlsTab = tab; controlsQuery = ""; controlsSearch.Text = ""; ListControls(); controlsPage?.ScrollToTop(); };
            return button;
        }

        // ---- The lists ----

        bool Found(params string[] words)
        {
            // Every word that was typed is in there somewhere, whatever the case, the accents or the width of the letters.
            string all = String.Join(" ", words);
            return controlsQuery.Split(new[] { ' ', '\u3000' }, StringSplitOptions.RemoveEmptyEntries).All(word =>
                CultureInfo.InvariantCulture.CompareInfo.IndexOf(all, word, CompareOptions.IgnoreCase | CompareOptions.IgnoreNonSpace |
                    CompareOptions.IgnoreKanaType | CompareOptions.IgnoreWidth) >= 0);
        }

        // Changed since they were last shown, in the VR menu for example: then nothing here goes back to what was before.
        bool ShortcutsChangedElsewhere()
        {
            return shortcutsReadFrom != null ? File.GetLastWriteTimeUtc(shortcutsReadFrom) != shortcutsReadAt : !preview && padPlaces != null && SelectedPackageMovesShortcuts();
        }

        void ListControls()
        {
            if (ShortcutsChangedElsewhere()) undoPad = undoKeys = null;
            choiceOf = -1;
            ReadShortcuts();
            controlsList.Children.Clear(); shortcutRows.Clear(); controlsUndo = controlsReset = null;
            bool searching = controlsQuery != "";
            foreach (Button tab in controlsTabs.Children)
            {
                bool chosen = !searching && Convert.ToString(tab.Tag) == "controlsTab:" + controlsTab;
                tab.Background = chosen ? accent : Color("#1B2444"); tab.Foreground = chosen ? background : foreground;
                AutomationProperties.SetItemStatus(tab, chosen ? text["current"] : "");
            }
            if (searching || controlsTab == "pad") ListShortcuts(false, searching);
            if (searching || controlsTab == "keyboard") ListShortcuts(true, searching);
            if (searching || controlsTab == "advice") ListAdvice(searching);
            if (controlsList.Children.Count == 0) controlsList.Children.Add(Label(text["controlsNothing"], 13, muted));
            UpdateControls();
        }

        // The mod's texts name some shortcuts by the button they shipped with ("L3 + A resets position too").
        string WithOwnButtons(string words)
        {
            if (padPlaces == null || !words.Contains("L3 + ")) return words;
            var names = new[] { "A", "B", "LB", "RB", "LT", "RT", "View", "Menu" };
            return Regex.Replace(words, @"L3 \+ (LB|RB|LT|RT|View|Menu|A|B)(?![A-Za-z])", found =>
            {
                int place = padPlaces[Array.IndexOf(names, found.Groups[1].Value)];
                return "L3 + " + (place < names.Length ? names[place] : Guide().buttons[place]);
            });
        }

        Border ControlsCard(UIElement content)
        {
            return new Border { Background = card, BorderBrush = line, BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(12),
                Padding = new Thickness(18, 8, 18, 8), Margin = new Thickness(0, 4, 0, 12), Child = content };
        }
        TextBlock ControlsHeading(string words)
        { var heading = Label(words, 15); heading.FontWeight = FontWeights.SemiBold; heading.Margin = new Thickness(0, 8, 0, 2); return heading; }

        void ListShortcuts(bool keyboard, bool searching)
        {
            var list = Guide(); var places = keyboard ? keyPlaces : padPlaces; var shortcuts = list.Shortcuts(keyboard);
            var rows = new StackPanel();
            for (int i = 0; i < shortcuts.Count; i++)
            {
                var shortcut = shortcuts[i];
                if (searching && !Found(shortcut.name, shortcut.help, list.Shown(keyboard, places[i]))) continue;
                if (rows.Children.Count != 0) rows.Children.Add(new Border { Height = 1, Background = line });
                rows.Children.Add(ShortcutLine(keyboard, i, shortcut));
            }
            Func<FixedRow, bool> wanted = row => !searching || Found(row.keys, row.does, row.when);
            var groups = list.@fixed.Where(group => (group.device == "keyboard") == keyboard && group.rows.Any(wanted)).ToList();
            if (searching && rows.Children.Count + groups.Count != 0) controlsList.Children.Add(ControlsHeading(text[keyboard ? "controlsKeyboard" : "controlsPad"]));
            if (!searching)
            {
                controlsList.Children.Add(Label(!keyboard ? text["controlsPadHow"] : vrKey == 0 ? text["controlsKeyboardOff"] :
                    String.Format(text["controlsKeyboardHow"], list.vrKeys[vrKey]), 13));
                controlsList.Children.Add(Label(text["controlsChange"] + (keyboard ? "" : " " + text["controlsOtherPads"]), 12, muted));
            }
            if (rows.Children.Count != 0) controlsList.Children.Add(ControlsCard(rows));
            if (!searching)
            {
                controlsReset = PageButton("controlsReset", () => MoveShortcuts(keyboard, shortcuts.Select(shortcut => shortcut.standard).ToArray()));
                controlsUndo = PageButton("controlsUndo", UndoShortcuts);
                controlsList.Children.Add(Wrap(controlsReset, controlsUndo));
                controlsList.Children.Add(ControlsHeading(text["controlsFixed"]));
            }
            foreach (var group in groups)
            {
                var lines = new StackPanel(); string when = "";
                foreach (var row in group.rows.Where(wanted))
                {
                    if (row.when != when) { when = row.when; if (when != "") { var under = Label(when, 12, accent); under.Margin = new Thickness(0, 8, 0, 0); lines.Children.Add(under); } }
                    lines.Children.Add(FixedLine(row));
                }
                if (group.title != "")
                { var title = Label(group.title, 11, muted); title.FontWeight = FontWeights.SemiBold; title.Margin = new Thickness(2, 4, 0, 0); controlsList.Children.Add(title); }
                controlsList.Children.Add(ControlsCard(lines));
            }
        }

        Button PageButton(string key, Action run)
        {
            var button = new Button { Content = text[key], Tag = key, Padding = new Thickness(14, 8, 14, 8), Margin = new Thickness(0, 0, 8, 8),
                Background = Color("#1B2444"), Foreground = foreground, Cursor = Cursors.Hand };
            ToolTipService.SetShowOnDisabled(button, true);
            button.Click += (s, e) => run();
            return button;
        }

        UIElement ShortcutLine(bool keyboard, int index, ShortcutInfo shortcut)
        {
            var grid = new Grid { Margin = new Thickness(0, 7, 0, 7) };
            grid.ColumnDefinitions.Add(new ColumnDefinition()); grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(200) });
            var words = new StackPanel { Margin = new Thickness(0, 0, 16, 0), VerticalAlignment = VerticalAlignment.Center };
            var name = Label(shortcut.name, 14); name.FontWeight = FontWeights.SemiBold; name.Margin = new Thickness(0);
            var help = Label(shortcut.help, 12, muted); help.Margin = new Thickness(0, 1, 0, 0);
            words.Children.Add(name); words.Children.Add(help); grid.Children.Add(words);
            var list = Guide();
            var choice = Choice(Enumerable.Range(0, list.Places(keyboard)).Select(place => list.Shown(keyboard, place)).ToArray());
            choice.SelectedIndex = (keyboard ? keyPlaces : padPlaces)[index];
            choice.FlowDirection = FlowDirection.LeftToRight; choice.VerticalAlignment = VerticalAlignment.Center;
            AutomationProperties.SetName(choice, shortcut.name); ToolTipService.SetShowOnDisabled(choice, true);
            // The wheel scrolls the page. On a list that has the focus it would change the shortcut.
            choice.PreviewMouseWheel += (s, e) =>
            {
                if (choice.IsDropDownOpen) return;
                e.Handled = true;
                grid.RaiseEvent(new MouseWheelEventArgs(e.MouseDevice, e.Timestamp, e.Delta) { RoutedEvent = MouseWheelEvent });
            };
            choice.DropDownOpened += (s, e) => choiceOf = -1;
            choice.LostKeyboardFocus += (s, e) => { if (!choice.IsKeyboardFocusWithin) choiceOf = -1; };
            choice.SelectionChanged += (s, e) => { if (!rendering && choice.SelectedIndex >= 0) ChooseShortcut(keyboard, index, choice.SelectedIndex); };
            Grid.SetColumn(choice, 1); grid.Children.Add(choice);
            shortcutRows.Add(new ShortcutRow { Keyboard = keyboard, Index = index, Choice = choice });
            return grid;
        }

        UIElement FixedLine(FixedRow row)
        {
            var grid = new Grid { Margin = new Thickness(0, 4, 0, 4) };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(210) }); grid.ColumnDefinitions.Add(new ColumnDefinition());
            var keys = Label(row.keys, 13); keys.FontWeight = FontWeights.SemiBold; keys.Margin = new Thickness(0, 0, 12, 0);
            var does = Label(row.does, 13, muted); does.Margin = new Thickness(0);
            Grid.SetColumn(does, 1); grid.Children.Add(keys); grid.Children.Add(does);
            return grid;
        }

        // ---- What to try first ----

        void ListAdvice(bool searching)
        {
            var topics = new List<AdviceTopic> { new AdviceTopic { title = text["adviceFirst"], about = text["adviceFirstAbout"], intro = text["adviceFirstIntro"],
                settings = Guide().first.Select((setting, i) => new SettingInfo { page = setting.page, name = setting.name, help = text["advice" + (i + 1)] }).ToList() } };
            topics.AddRange(Guide().topics);
            bool introduced = false;
            foreach (var topic in topics)
            {
                if (searching && !Found(topic.title, topic.about) && !topic.settings.Any(setting => Found(setting.page, WithOwnButtons(setting.name), WithOwnButtons(setting.help)))) continue;
                if (!introduced)
                {
                    if (searching) controlsList.Children.Add(ControlsHeading(text["controlsAdvice"]));
                    controlsList.Children.Add(Label(text["adviceWhere"], 13)); introduced = true;
                }
                var body = new StackPanel { Margin = new Thickness(4, 6, 0, 4) };
                body.Children.Add(Label(topic.intro, 12, muted));
                for (int i = 0; i < topic.settings.Count; i++) body.Children.Add(AdviceLine(i + 1, topic.settings[i]));
                var heading = new StackPanel { Margin = new Thickness(6, 0, 0, 0) };
                var title = Label(topic.title, 15); title.FontWeight = FontWeights.SemiBold; title.Margin = new Thickness(0);
                var about = Label(topic.about, 12, muted); about.Margin = new Thickness(0, 1, 0, 0);
                heading.Children.Add(title); heading.Children.Add(about);
                var fold = new Expander { Header = heading, Foreground = foreground, Content = body, IsExpanded = searching || topic == topics[0] };
                AutomationProperties.SetName(fold, topic.title);
                controlsList.Children.Add(ControlsCard(fold));
            }
        }

        UIElement AdviceLine(int number, SettingInfo setting)
        {
            var grid = new Grid { Margin = new Thickness(0, 6, 0, 6) };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(26) }); grid.ColumnDefinitions.Add(new ColumnDefinition());
            var count = Label(number.ToString(CultureInfo.InvariantCulture), 13, accent); count.FontWeight = FontWeights.SemiBold; count.Margin = new Thickness(0);
            var words = new StackPanel(); Grid.SetColumn(words, 1);
            var name = new TextBlock { FontSize = 14, TextWrapping = TextWrapping.Wrap, Foreground = foreground };
            name.Inlines.Add(new System.Windows.Documents.Run(WithOwnButtons(setting.name)) { FontWeight = FontWeights.SemiBold });
            name.Inlines.Add(new System.Windows.Documents.Run("   " + setting.page) { FontSize = 12, Foreground = accent });
            var help = Label(WithOwnButtons(setting.help), 12, muted); help.Margin = new Thickness(0, 1, 0, 0);
            words.Children.Add(name); words.Children.Add(help); grid.Children.Add(count); grid.Children.Add(words);
            return grid;
        }

        // ---- The player's shortcuts ----

        bool GameOpen()
        {
            if (gameOpenOverride != null) return gameOpenOverride();
            var open = Process.GetProcessesByName("Client-Win64-Shipping");
            foreach (var process in open) process.Dispose();
            return open.Length != 0;
        }

        // Does the version in use know shortcuts on other buttons? Read from its own files, never assumed.
        bool SelectedPackageMovesShortcuts()
        {
            if (store.Selected == null) return false;
            string folder = store.Folder(store.Selected);
            if (shortcutPackage == folder) return shortcutPackageKnows;
            bool knows = false;
            try
            {
                string app = Path.Combine(folder, "app");
                var builds = Json.Read<Dictionary<string, object>>(File.ReadAllText(Path.Combine(app, "dev", "wuwa-builds.json")))["builds"] as System.Collections.IEnumerable;
                foreach (var build in builds.OfType<Dictionary<string, object>>().Where(build => Json.Text(build, "id") == CurrentBuild()))
                    knows = File.ReadAllText(Path.Combine(app, Json.Text(build, "seed"), "scripts", "02_WuWaVR_PolarControls.lua")).Contains("WuWaControls_PadMap");
            }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException || error is KeyNotFoundException ||
                error is ArgumentException || error is InvalidOperationException || error is NullReferenceException) { return false; }
            shortcutPackage = folder; shortcutPackageKnows = knows;
            return knows;
        }

        // Why nothing can be changed here now; null when it can.
        string ShortcutsLocked()
        {
            if (preview) return null;
            if (store.Selected == null) return "controlsStartOnce";
            if (!SelectedPackageMovesShortcuts()) return "controlsOld";
            if (!connectionReady) return "connectionRequired";
            var job = Json.Child(status, "job");
            if (Json.Flag(status, "gameRunning")) return "controlsGameOpen";
            if (operation != null || Json.Flag(job, "running") || Json.Flag(status, "injectorRunning") || LauncherBridge.LaunchWorkerRunning(status)) return "busy";
            // Another version's settings are in use until this one has been started; they stay as they are.
            if (!Json.Flag(status, "selectionMatches") || Json.Text(status, "selected") != CurrentBuild() || noSettings || !File.Exists(SettingsFile())) return "controlsStartOnce";
            return null;
        }

        void ReadShortcuts()
        {
            Dictionary<string, string> settings = null;
            string path = SettingsFile();
            if (!preview && SelectedPackageMovesShortcuts())
            {
                try
                {
                    // The time first: a change while it is read is then seen as one.
                    var at = File.GetLastWriteTimeUtc(path);
                    settings = ShortcutFile.Read(path);
                    shortcutsReadAt = at; shortcutsReadFrom = path;
                }
                catch (Exception error) when (error is IOException || error is UnauthorizedAccessException) { shortcutsReadFrom = null; if (padPlaces != null) return; }
            }
            else if (preview && padPlaces != null) return;
            else shortcutsReadFrom = null;
            noSettings = settings == null;
            vrKey = ShortcutFile.Place(settings, "WuWaControls_KeyboardVrKey", 1, 3);
            padPlaces = ShortcutFile.Places(settings, Guide().pad, Guide().buttons.Count);
            keyPlaces = ShortcutFile.Places(settings, Guide().keyboard, Guide().keys.Length);
        }

        // Keeps the page in step with what the helper reports and with changes made in the VR menu.
        void UpdateControls()
        {
            if (controlsList == null || !controlsVisible || controlsList.Children.Count == 0) return;
            if (ShortcutsChangedElsewhere())
            { ReadShortcuts(); choiceOf = -1; undoPad = undoKeys = null; ShowShortcuts(); }
            string locked = ShortcutsLocked();
            bool shortcuts = controlsTab != "advice" || controlsQuery != "";
            controlsNote.Text = locked == null ? "" : text[locked];
            controlsNote.Visibility = locked != null && locked != "busy" && shortcuts ? Visibility.Visible : Visibility.Collapsed;
            foreach (var row in shortcutRows) { row.Choice.IsEnabled = locked == null; row.Choice.ToolTip = locked == null ? null : text[locked]; }
            if (controlsReset != null)
            {
                bool keyboard = controlsTab == "keyboard"; var places = keyboard ? keyPlaces : padPlaces;
                controlsReset.IsEnabled = locked == null && !places.SequenceEqual(Guide().Shortcuts(keyboard).Select(shortcut => shortcut.standard));
                // Only where the change can be seen: not the controller's from the keyboard's list.
                bool undoHere = undoPad != null && (controlsQuery != "" || !(keyboard ? undoKeys.SequenceEqual(keyPlaces) : undoPad.SequenceEqual(padPlaces)));
                controlsUndo.Visibility = undoHere ? Visibility.Visible : Visibility.Collapsed; controlsUndo.IsEnabled = locked == null;
            }
        }

        void ShowShortcuts()
        {
            bool was = rendering; rendering = true;
            try { foreach (var row in shortcutRows) row.Choice.SelectedIndex = (row.Keyboard ? keyPlaces : padPlaces)[row.Index]; }
            finally { rendering = was; }
        }

        void ChooseShortcut(bool keyboard, int one, int place)
        {
            var now = keyboard ? keyPlaces : padPlaces;
            if (choiceOf != one || choiceOfKeyboard != keyboard) { beforeChoice = now; choiceOf = one; choiceOfKeyboard = keyboard; undoPad = padPlaces; undoKeys = keyPlaces; }
            var undo = new[] { undoPad, undoKeys };
            SaveShortcuts(keyboard ? padPlaces : ShortcutFile.Swap(beforeChoice, one, place), keyboard ? ShortcutFile.Swap(beforeChoice, one, place) : keyPlaces, undo[0], undo[1]);
        }
        void MoveShortcuts(bool keyboard, int[] places)
        { choiceOf = -1; SaveShortcuts(keyboard ? padPlaces : places, keyboard ? places : keyPlaces, padPlaces, keyPlaces); }
        void UndoShortcuts()
        { if (undoPad == null) return; choiceOf = -1; SaveShortcuts(undoPad, undoKeys, padPlaces, keyPlaces); }

        void SaveShortcuts(int[] pad, int[] keyboard, int[] beforePad, int[] beforeKeys)
        {
            string locked = ShortcutsLocked() ?? (!preview && GameOpen() ? "controlsGameOpen" : null);
            string problem = locked == null ? null : text[locked];
            if (locked == null && !preview)
            {
                // The helper switches versions, and with them this file, under the same lock.
                using (var switching = new Mutex(false, switchLock))
                {
                    bool held;
                    try { held = switching.WaitOne(0); } catch (AbandonedMutexException) { held = true; }
                    if (!held) problem = text["busy"];
                    else
                    {
                        try
                        {
                            // Changed by someone else since it was shown: show that first, change nothing.
                            if (File.GetLastWriteTimeUtc(SettingsFile()) != shortcutsReadAt) problem = text["controlsChanged"];
                            else
                            {
                                var values = new Dictionary<string, int>();
                                for (int i = 0; i < pad.Length; i++) values[Guide().pad[i].key] = pad[i];
                                for (int i = 0; i < keyboard.Length; i++) values[Guide().keyboard[i].key] = keyboard[i];
                                ShortcutFile.Write(SettingsFile(), values);
                            }
                        }
                        catch (Exception error) when (error is IOException || error is UnauthorizedAccessException || error is InvalidDataException)
                        { problem = text["controlsNotSaved"] + " " + error.Message; }
                        finally { switching.ReleaseMutex(); }
                    }
                }
            }
            if (problem == null) { padPlaces = pad; keyPlaces = keyboard; undoPad = beforePad; undoKeys = beforeKeys; }
            else { choiceOf = -1; undoPad = undoKeys = null; }
            if (!preview) ReadShortcuts();
            operationText.Text = problem ?? text["controlsSaved"];
            operationText.Foreground = problem != null && locked == null ? danger : muted;
            ShowShortcuts(); UpdateControls();
        }
    }
}
