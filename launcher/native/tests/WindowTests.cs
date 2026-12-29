using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Reflection;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;
using WuWaVR.Manager;

// Actual WPF control events, entirely offscreen. No Show, HWND creation, UI
// Automation, synthesized desktop input, clipboard, network or helper processes.
public static partial class WindowTests
{
    const BindingFlags PrivateInstance = BindingFlags.Instance | BindingFlags.NonPublic;
    static void Check(bool value, string message) { if (!value) throw new Exception("Window regression: " + message); }
    static T Field<T>(MainWindow window, string name)
    { return (T)typeof(MainWindow).GetField(name, PrivateInstance).GetValue(window); }
    static void Set(MainWindow window, string name, object value)
    { typeof(MainWindow).GetField(name, PrivateInstance).SetValue(window, value); }
    static object Invoke(MainWindow window, string method, params object[] arguments)
    { return typeof(MainWindow).GetMethod(method, PrivateInstance).Invoke(window, arguments); }
    static Button Button(MainWindow window, string key)
    { return Field<List<Button>>(window, "actions").Single(b => Convert.ToString(b.Tag) == key); }
    static void Offscreen(MainWindow window)
    { Check(!window.IsVisible && PresentationSource.FromVisual(window) == null, "test window acquired a visible presentation source"); }
    static IEnumerable<DependencyObject> Tree(DependencyObject root)
    {
        yield return root;
        foreach (var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
            foreach (var item in Tree(child)) yield return item;
    }
    static void PumpUntil(Func<bool> complete, string operation)
    {
        if (complete()) return;
        var frame = new DispatcherFrame(); var elapsed = Stopwatch.StartNew();
        var timer = new DispatcherTimer(DispatcherPriority.Background) { Interval = TimeSpan.FromMilliseconds(10) };
        timer.Tick += (s, e) => { if (complete() || elapsed.Elapsed > TimeSpan.FromSeconds(10)) frame.Continue = false; };
        timer.Start();
        try { Dispatcher.PushFrame(frame); }
        finally { timer.Stop(); }
        Check(complete(), operation + " did not finish within ten seconds");
    }
    static void Drain()
    {
        bool done = false;
        Dispatcher.CurrentDispatcher.BeginInvoke(DispatcherPriority.ContextIdle, new Action(() => done = true));
        PumpUntil(() => done, "offscreen layout callbacks");
    }
    static void Click(MainWindow window, Button button)
    {
        Check(button.IsEnabled, "button unexpectedly disabled: " + button.Content);
        button.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
        PumpUntil(() => Field<CancellationTokenSource>(window, "operation") == null && !Field<bool>(window, "polling"), "button " + button.Content);
        Drain(); Offscreen(window);
    }
    static void Connect(MainWindow window)
    {
        var task = (Task)Invoke(window, "Connect", CancellationToken.None);
        PumpUntil(() => task.IsCompleted, "fixture helper connection"); task.GetAwaiter().GetResult();
        Offscreen(window);
    }
    static void Await(MainWindow window, string method, params object[] arguments)
    {
        var task = (Task)Invoke(window, method, arguments);
        PumpUntil(() => task.IsCompleted, method); task.GetAwaiter().GetResult(); Offscreen(window);
    }
    static void Load(MainWindow window)
    {
        window.RaiseEvent(new RoutedEventArgs(FrameworkElement.LoadedEvent));
        PumpUntil(() => Field<CancellationTokenSource>(window, "operation") == null && !Field<bool>(window, "polling"), "startup");
        Field<DispatcherTimer>(window, "poll").Stop(); Offscreen(window);
    }
    static void Refresh(MainWindow window)
    {
        var task = (Task)Invoke(window, "RefreshStatus");
        PumpUntil(() => task.IsCompleted, "fixture status refresh"); task.GetAwaiter().GetResult();
    }
    static RecoveryReport RecoveryFixture()
    {
        return new RecoveryReport { ScannedUtc = "2026-10-06T20:00:00Z", Message = "Fixture identity scan", Candidates = new List<RecoveryCandidate> {
            new RecoveryCandidate { Pid = 101, StartedUtc = "2026-10-06T19:00:00Z", Executable = @"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe", Script = @"C:\fixture\app\dev\start-wuwa-build.ps1", CommandLine = "private-command-line-token", Kind = "Startup worker", Eligible = true, Reason = "Fixture exact identity" },
            new RecoveryCandidate { Pid = 202, StartedUtc = "2026-10-06T19:01:00Z", Executable = @"C:\fixture\python\pythonw.exe", Script = @"C:\fixture\app\dev\wuwa_player.py", Kind = "Launcher helper", Eligible = true, Reason = "Fixture idle helper" },
            new RecoveryCandidate { Pid = 303, StartedUtc = "2026-10-06T19:02:00Z", Executable = @"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe", Script = @"C:\fixture\app\dev\wuwa-runtime.ps1", Kind = "Runtime/profile worker", Eligible = false, Reason = "Fixture runtime mutation is protected" }
        } };
    }
    static ControllerDiagnostics.Report ControllerSnapshot()
    {
        return new ControllerDiagnostics.Report {
            CheckedAtUtc = new DateTime(2026, 10, 4, 2, 0, 0, DateTimeKind.Utc), XInputStatus = "available", HelpersStatus = "available",
            Slots = Enumerable.Range(0, 4).Select(i => new ControllerDiagnostics.Slot { Index = i, Status = i == 0 ? "connected" : "disconnected" }).ToList(),
            HidHide = new ControllerDiagnostics.HidHideReport { Status = "available", Installed = true, Cloaking = true, Inverse = false,
                HiddenDeviceCount = 2, ApplicationRuleCount = 1, XboxCompatibleHiddenCount = 2, ExplicitVirtualHiddenCount = 1,
                GameRulePresent = false, ApplicationRules = new[] { "Reality Runner", @"C:\Users\private-person\secret-serial.exe" } },
            Helpers = new[] { "Reality Runner", @"C:\Users\private-person\secret-serial.exe" },
            Findings = new[] { "hidhide_active", "shared_xinput_visibility", "secret-serial" }
        };
    }

    sealed class NoDownload : HttpMessageHandler
    {
        public int Requests;
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
        { Requests++; throw new InvalidOperationException("An offscreen test attempted a download: " + request.RequestUri); }
    }
    sealed class HelperHttp : HttpMessageHandler
    {
        readonly PackageStore store;
        public int Stops, RecordStarts, RecordStops, Cancels, RuntimeChanges, ReadinessChecks, Resets, Launches, RiskAcknowledgements, StatusReads;
        public string RuntimeBody, LaunchBody, RecordingBody, IdentityRoot, OfflineFolder, RejectedTokenFolder;
        public string DiagnosticsReply = "Fixture backend diagnostics", DiagnosticsFailure;
        public int IdentityPid = int.MaxValue;
        public bool RejectRecordStart, AllowRecordStart, AllowLaunch, RejectLaunch, AllowGameSettings, RejectGameSettings;
        public bool RejectCancel, KeepCancelRunning, StallStatus, RestoreFails;
        public int Restores;
        public object SettingsChoice; public bool RejectSettingsChoice; public int SettingsQuestions;
        public bool StallCancelStatus;
        public int CompleteCancelAfterReads, CancelStatusReads;
        public int GameSettingsWrites;
        public string SettingsFile;
        public readonly List<string> Writes = new List<string>();
        public Dictionary<string, object> Status = new Dictionary<string, object> {
            { "openxr", new Dictionary<string, object> { { "available", true }, { "name", "Fixture headset" }, { "isSimulator", false }, { "launchReady", true } } },
            { "game", new Dictionary<string, object> { { "saved", true }, { "mode", "manual" }, { "launcher", "" }, { "problem", "" } } },
            { "job", new Dictionary<string, object> { { "running", false } } }, { "recording", new Dictionary<string, object> { { "running", false }, { "available", true }, { "sources", new Dictionary<string, object> { { "simulator", true }, { "steamvr", true } } } } },
            { "gameRunning", false }, { "injectorRunning", false }
        };
        public HelperHttp(PackageStore store) { this.store = store; }
        static Task<HttpResponseMessage> Reply(object value, HttpStatusCode code = HttpStatusCode.OK)
        { return Task.FromResult(new HttpResponseMessage(code) { Content = new StringContent(Json.Write(value), Encoding.UTF8, "application/json") }); }
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
        {
            token.ThrowIfCancellationRequested();
            if (store.Selected != null && store.Selected.folder == OfflineFolder) throw new HttpRequestException("Fixture helper is absent.");
            Check(request.RequestUri.GetLeftPart(UriPartial.Authority) == "http://127.0.0.1:34671", "unexpected helper address");
            if (request.Method == HttpMethod.Get)
            {
                switch (request.RequestUri.AbsolutePath)
                {
                    case "/api/identity":
                        Check(store.Selected != null, "identity requested with no selected package");
                        // A nonexistent positive PID keeps stop waits off real processes.
                        return Reply(new { app = "wuwa-vr-player-launcher", root = IdentityRoot ?? Path.Combine(store.Folder(store.Selected), "app"), pid = IdentityPid });
                    case "/": return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { Content = new StringContent(
                        store.Selected != null && store.Selected.folder == RejectedTokenFolder ? "Fixture unsupported helper interface" : "<meta name=\"wuwa-token\" content=\"window_fixture\">") });
                    case "/api/status":
                        StatusReads++;
                        if (Cancels > 0) {
                            CancelStatusReads++;
                            if (StallCancelStatus) return StalledReply(token);
                            if (CompleteCancelAfterReads > 0 && CancelStatusReads >= CompleteCancelAfterReads) {
                                Status["launch"] = new Dictionary<string, object> { { "current", true }, { "running", false }, { "cancellable", false }, { "phase", "cancelled" }, { "message", "Fixture worker stopped after its normal polling interval" } };
                                Status["job"] = new Dictionary<string, object> { { "running", false } };
                            }
                        }
                        return StallStatus ? StalledReply(token) : Reply(Status);
                    case "/api/diagnostics":
                        if (DiagnosticsFailure != null) throw new HttpRequestException(DiagnosticsFailure);
                        return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { Content = new StringContent(DiagnosticsReply) });
                }
            }
            if (request.Method == HttpMethod.Post)
            {
                Check(request.Headers.GetValues("Origin").Single() == "http://127.0.0.1:34671", "missing fixture origin");
                Check(request.Headers.GetValues("X-WuWa-Token").Single() == "window_fixture", "missing fixture token");
                Writes.Add(request.RequestUri.AbsolutePath);
                switch (request.RequestUri.AbsolutePath)
                {
                    case "/api/language":
                        var language = Json.Read<Dictionary<string, object>>(request.Content.ReadAsStringAsync().GetAwaiter().GetResult());
                        Check(language.Count == 1 && new[] { "en", "zh-Hans" }.Contains(Json.Text(language, "language")), "unexpected language write");
                        return Reply(new { ok = true });
                    case "/api/stop": Stops++; return Reply(new { ok = true });
                    case "/api/settings":
                        var settings = Json.Read<Dictionary<string, object>>(request.Content.ReadAsStringAsync().GetAwaiter().GetResult());
                        if (AllowGameSettings && settings.Count == 2 && (Json.Text(settings, "gameStart") == "launcher" || Json.Text(settings, "gameStart") == "steam"))
                        {
                            GameSettingsWrites++;
                            if (RejectGameSettings) return Reply(new { error = "Fixture game choice rejected" }, HttpStatusCode.BadRequest);
                            string launcher = Json.Text(settings, "gameLauncher"), mode = Json.Text(settings, "gameStart");
                            Status["game"] = new Dictionary<string, object> { { "saved", true }, { "mode", mode }, { "launcher", launcher }, { "problem", "" } };
                            if (SettingsFile != null) Json.Save(SettingsFile, new { gameStart = mode, gameLauncher = launcher });
                            return Reply(new { ok = true });
                        }
                        Check(AllowLaunch && settings.Count == 1 && Json.Flag(settings, "riskAcknowledged"), "unexpected settings write: only explicit launch risk acceptance is supported");
                        RiskAcknowledgements++; Status["riskAcknowledged"] = true; return Reply(new { ok = true });
                    case "/api/settings-choice":
                        SettingsQuestions++;
                        Check(Json.Text(Json.Read<Dictionary<string, object>>(request.Content.ReadAsStringAsync().GetAwaiter().GetResult()), "id") == store.Selected.release.buildId, "settings asked for another version");
                        return RejectSettingsChoice ? Reply(new { error = "Fixture question failed" }, HttpStatusCode.InternalServerError) : Reply(SettingsChoice);
                    case "/api/launch":
                        Check(AllowLaunch, "launch route was not enabled for this test");
                        LaunchBody = request.Content.ReadAsStringAsync().GetAwaiter().GetResult();
                        var launch = Json.Read<Dictionary<string, object>>(LaunchBody);
                        Check(launch.Count == (launch.ContainsKey("settings") ? 2 : 1) && Json.Text(launch, "id") == store.Selected.release.buildId, "launch did not target only the current installed build");
                        Check(Json.Flag(Status, "riskAcknowledged") && Writes.Count >= 2 && Writes[Writes.Count - 2] == "/api/settings", "launch did not follow explicit risk acknowledgement");
                        Launches++;
                        if (RejectLaunch) return Reply(new { error = "Fixture Windows permission was declined" }, HttpStatusCode.BadRequest);
                        Status["job"] = new Dictionary<string, object> { { "kind", "launch" }, { "running", true }, { "message", "Fixture launch waiting for the game" } };
                        Status["launch"] = new Dictionary<string, object> { { "phase", "waiting" }, { "firstFrameSeen", false } };
                        return Reply(new { ok = true });
                    case "/api/record-start":
                        Check(AllowRecordStart || RejectRecordStart, "recording route was not enabled for this test");
                        RecordingBody = request.Content.ReadAsStringAsync().GetAwaiter().GetResult();
                        var capture = Json.Read<Dictionary<string, object>>(RecordingBody);
                        Check(capture.Count == 8 && capture.ContainsKey("videoOnly") && capture["videoOnly"] is bool &&
                            capture.ContainsKey("soundFiles") && capture["soundFiles"] is bool &&
                            capture.ContainsKey("sound") && capture["sound"] is bool &&
                            capture.ContainsKey("microphone") && capture["microphone"] is string &&
                            new[] { "50", "75", "100", "150", "200", "300" }.Contains(Json.Text(capture, "micVolume")) &&
                            new[] { "30", "45", "60" }.Contains(Json.Text(capture, "fps")) &&
                            new[] { "720", "1024", "1280", "1536", "2048" }.Contains(Json.Text(capture, "eyeWidth")) &&
                            new[] { "auto", "steamvr", "simulator" }.Contains(Json.Text(capture, "source")), "invalid recording options sent");
                        RecordStarts++;
                        if (RejectRecordStart) return Reply(new { error = "Fixture recorder unavailable" }, HttpStatusCode.BadRequest);
                        Json.Child(Status, "recording")["running"] = true;
                        Status["job"] = new Dictionary<string, object> { { "kind", "recording" }, { "running", true }, { "message", "Fixture recording in progress" } };
                        return Reply(new { ok = true });
                    case "/api/record-stop":
                        Check(Json.Flag(Json.Child(Status, "recording"), "running"), "stop requested without an active recording");
                        // The real endpoint requests stop; the recording job finishes later.
                        RecordStops++; Json.Child(Status, "recording")["stopping"] = true;
                        return Reply(new { ok = true });
                    case "/api/cancel":
                        Check(LauncherBridge.CanCancelLaunch(Status), "cancellation sent outside a waiting launch");
                        Cancels++;
                        if (RejectCancel) return Reply(new { error = "Fixture startup owner cannot be verified; use process recovery" }, HttpStatusCode.Conflict);
                        if (KeepCancelRunning) return Reply(new { ok = true, message = "Cancellation requested; worker has not acknowledged" });
                        Status["launch"] = new Dictionary<string, object> { { "current", true }, { "running", false }, { "cancellable", false }, { "phase", "cancelled" }, { "message", "Fixture launch cancelled before the game started" }, { "firstFrameSeen", false } };
                        Status["job"] = new Dictionary<string, object> { { "kind", "launch" }, { "running", false }, { "code", 0 }, { "output", "Fixture launch cancelled before the game started" } };
                        return Reply(new { ok = true });
                    case "/api/restore":
                        Restores++;
                        Status["job"] = new Dictionary<string, object> { { "kind", "restore" }, { "running", false }, { "error", RestoreFails }, { "code", RestoreFails ? 1 : 0 },
                            { "output", RestoreFails ? "Fixture: close the game before restoring" : "Restored the pre-install profile." } };
                        if (!RestoreFails) { Status["restoredOriginalAt"] = "2026-11-04T00:00:00Z"; Status["selected"] = ""; }
                        return Reply(new { ok = true });
                    case "/api/check":
                        ReadinessChecks++;
                        Status["job"] = new Dictionary<string, object> { { "kind", "check" }, { "running", false }, { "code", 0 }, { "output", "Ready to apply. This build is not applied yet." } };
                        return Reply(new { ok = true });
                    case "/api/runtime":
                        RuntimeChanges++; RuntimeBody = request.Content.ReadAsStringAsync().GetAwaiter().GetResult();
                        var body = Json.Read<Dictionary<string, object>>(RuntimeBody);
                        bool simulator = Json.Text(body, "mode") == "simulator";
                        Check(Json.Text(body, "expectedActive") == Json.Text(Json.Child(Status, "openxr"), "manifest"), "runtime request omitted current manifest race guard");
                        Status["openxr"] = new Dictionary<string, object> { { "name", simulator ? "OpenXR Simulator" : "SteamVR" }, { "available", true }, { "canHeadset", true }, { "canSimulator", true }, { "isSimulator", simulator }, { "isBundledSimulator", simulator }, { "manifest", simulator ? "fixture-simulator.json" : "fixture-headset.json" } };
                        Status["job"] = new Dictionary<string, object> { { "kind", "runtime" }, { "running", false }, { "code", 0 }, { "output", "Fixture runtime changed." } };
                        return Reply(new { ok = true });
                    case "/api/apply":
                        var reset = Json.Read<Dictionary<string, object>>(request.Content.ReadAsStringAsync().GetAwaiter().GetResult());
                        Check(Json.Flag(reset, "reset") && Json.Text(reset, "id") == store.Selected.release.buildId, "reset sent without explicit flag and active build");
                        Resets++; return Reply(new { ok = true });
                }
            }
            // Routes and request bodies are intentionally narrow. An unexpected
            // write fails inside this handler before any real I/O is possible.
            throw new InvalidOperationException("Unexpected fixture request: " + request.Method + " " + request.RequestUri);
        }
        static async Task<HttpResponseMessage> StalledReply(CancellationToken token)
        { await Task.Delay(Timeout.Infinite, token); throw new Exception("Unreachable cancelled fixture request"); }
    }
    sealed class Fixture : IDisposable
    {
        public readonly PackageStore Store;
        public readonly MainWindow Window;
        public readonly HelperHttp Http;
        public readonly NoDownload Downloads = new NoDownload();
        public readonly Installed A, B;
        readonly string folder;
        readonly bool shortcuts;
        public string Folder { get { return folder; } }
        // publicBetas: A and B are published betas (B newer and selected) instead of local candidates.
        // movesShortcuts: B, the version in use, can have shortcuts on other buttons.
        public Fixture(string root, bool install = true, bool oldSelectedHelper = false, bool publicBetas = false, bool movesShortcuts = false)
        {
            shortcuts = movesShortcuts;
            folder = Path.Combine(root, "window-ui", Guid.NewGuid().ToString("N"));
            Store = new PackageStore(Path.Combine(folder, "manager"));
            if (install)
            {
                A = AddPackage("a", true, publicBetas ? "2026-10-01T00:00:00Z" : null);
                B = AddPackage("b", !oldSelectedHelper, publicBetas ? "2026-10-02T00:00:00Z" : null);
            }
            string data = Path.Combine(folder, "backend");
            Json.Save(Path.Combine(data, "settings.json"), new { gameStart = "manual", gameLauncher = "" });
            Json.Save(Path.Combine(data, "launcher.json"), new { url = "http://127.0.0.1:34671/", pid = int.MaxValue });
            Window = new MainWindow(Store, data, false, "en");
            Set(Window, "closeOnlyConfirmOverride", new Func<string, bool>(message => false));
            Field<LauncherBridge>(Window, "bridge").Dispose();
            Field<RepoClient>(Window, "repo").Dispose();
            Http = new HelperHttp(Store) { SettingsFile = Path.Combine(data, "settings.json") };
            Set(Window, "bridge", (LauncherBridge)Activator.CreateInstance(typeof(LauncherBridge), BindingFlags.NonPublic | BindingFlags.Instance, null,
                new object[] { data, null, Http, new Func<string[]>(() => new string[0]), new Func<int, bool?>(pid => false) }, null));
            Set(Window, "repo", new RepoClient(Downloads));
            Set(Window, "discovery", new GameDiscovery.Result { Message = "gameManualSaved" });
            Set(Window, "status", Http.Status);
            Invoke(Window, "ShowStatus"); Offscreen(Window);
        }
        Installed AddPackage(string suffix, bool steamSupport, string published)
        {
            var release = Package(suffix, published, steamSupport);
            return Store.Install(Path.Combine(Store.Cache, release.sha256 + ".zip"), release, CancellationToken.None);
        }
        // An inert package in the download cache: a local candidate, or a public beta when published is set.
        public Release Package(string suffix, string published = null, bool steamSupport = true)
        {
            string id = (published == null ? "candidate-window-" : "beta-window-") + suffix, build = "window-" + suffix;
            var files = new Dictionary<string, byte[]> {
                { "python/pythonw.exe", Encoding.UTF8.GetBytes("Inert fixture. Never execute.") },
                { "app/dev/wuwa_player.py", Encoding.UTF8.GetBytes("# inert window fixture " + suffix) },
                { "app/dev/wuwa-builds.json", Encoding.UTF8.GetBytes("{}") },
                { "app/portable.json", Encoding.UTF8.GetBytes(Json.Write(new { packageId = "wuwa-vr-launcher-" + id, defaultBuild = build })) }
            };
            if (shortcuts && suffix == "b")
            {
                files["app/dev/wuwa-builds.json"] = Encoding.UTF8.GetBytes(Json.Write(new { schema = 1, builds = new[] { new { id = build, seed = "builds/" + build + "/profile" } } }));
                files.Add("app/builds/" + build + "/profile/scripts/02_WuWaVR_PolarControls.lua", Encoding.UTF8.GetBytes("-- inert\nget(\"WuWaControls_PadMap\")\n"));
            }
            if (steamSupport)
            {
                files.Add("app/dev/wuwa_game_start.py", Encoding.UTF8.GetBytes("# inert Steam identity fixture"));
                files.Add("app/dev/WuWaSteamStart.ps1", Encoding.UTF8.GetBytes("# inert Steam worker fixture"));
            }
            var hashes = new Dictionary<string, string>();
            foreach (var item in files)
                using (var sha = System.Security.Cryptography.SHA256.Create()) hashes[item.Key] = BitConverter.ToString(sha.ComputeHash(item.Value)).Replace("-", "").ToLowerInvariant();
            string archive = Path.Combine(folder, id + ".zip");
            using (var zip = ZipFile.Open(archive, ZipArchiveMode.Create))
            {
                foreach (var item in files) using (var output = zip.CreateEntry("WuWa VR/" + item.Key).Open()) output.Write(item.Value, 0, item.Value.Length);
                using (var output = new StreamWriter(zip.CreateEntry("WuWa VR/manifest.json").Open())) output.Write(Json.Write(new { packageId = "wuwa-vr-launcher-" + id, defaultBuild = build, files = hashes }));
            }
            var release = published == null
                ? new Release { id = id, buildId = build, channel = "candidate", gameVersion = "3.7", created = "2026-10-03T00:00:00Z" }
                : new Release { id = id, buildId = build, channel = "beta", gameVersion = "3.7", published = published,
                    url = "https://github.com/ChronoHaxx/wuwa-vr/releases/download/" + id + "/WuWa-VR-Launcher.zip",
                    notesUrl = "https://github.com/ChronoHaxx/wuwa-vr/releases/tag/" + id };
            release.size = new FileInfo(archive).Length; release.sha256 = RepoClient.Hash(archive);
            Directory.CreateDirectory(Store.Cache); File.Copy(archive, Path.Combine(Store.Cache, release.sha256 + ".zip"), true);
            return release;
        }
        public void Dispose()
        {
            var operation = Field<CancellationTokenSource>(Window, "operation");
            Set(Window, "allowClose", true); // Fixture disposal is not a user exit action.
            if (operation == null) Window.Close();
            else
            {
                // Never open MainWindow's close-busy MessageBox on a failing test.
                operation.Cancel(); Field<DispatcherTimer>(Window, "poll").Stop();
                Field<LauncherBridge>(Window, "bridge").Dispose(); Field<RepoClient>(Window, "repo").Dispose();
            }
        }
    }

    public static void Run(string root)
    {
        Check(Thread.CurrentThread.GetApartmentState() == ApartmentState.STA, "Tests.Main must have [STAThread]");
        var previousContext = SynchronizationContext.Current;
        SynchronizationContext.SetSynchronizationContext(new DispatcherSynchronizationContext(Dispatcher.CurrentDispatcher));
        try
        {
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); int prepares = 0, writes = f.Http.Writes.Count; string prompt = null;
                Set(w, "uninstallConfirmOverride", new Func<string, bool>(message => { prompt = message; return false; }));
                Set(w, "uninstallPrepareOverride", new Func<string, string, CancellationToken, Task<UninstallResult>>((manager, helper, c) => {
                    prepares++; throw new Exception("Declined cleanup must not run");
                }));
                Click(w, Button(w, "prepareUninstall"));
                Check(prepares == 0 && f.Http.Writes.Count == writes && prompt.Contains(Path.Combine(f.Store.Root, "versions")) && prompt.Contains(f.Store.Cache) &&
                    prompt.Contains("recordings and backups are kept") && prompt.Contains("before WuWa VR") && prompt.Contains("OpenXR") && f.Store.Selected != null,
                    "uninstall confirmation omitted scope/preservation or ran cleanup after decline");
                Console.WriteLine("PASS WINDOW Prepare uninstall confirms exact download paths and preservation; declining performs no cleanup (inert service only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); int prepares = 0, writes = f.Http.Writes.Count;
                Set(w, "uninstallConfirmOverride", new Func<string, bool>(message => true));
                Set(w, "uninstallPrepareOverride", new Func<string, string, CancellationToken, Task<UninstallResult>>((manager, helper, c) => {
                    prepares++; Check(manager == f.Store.Root && helper == Field<LauncherBridge>(w, "bridge").Data && c.CanBeCanceled,
                        "cleanup did not target manager/helper roots through the cancellable shared service");
                    // Simulate the shared service committing its state update. No
                    // app/profile/game files or real processes exist in this fixture.
                    var updated = new PackageStore(manager); updated.State.installed.Clear(); updated.State.selected = null; updated.State.previous = null; updated.Save();
                    return Task.FromResult(new UninstallResult { RemovedFiles = 5, Message = "Fixture unused packages removed",
                        RetainedReasons = new List<string>(), ReportPath = Path.Combine(manager, "uninstall-report.txt") });
                }));
                Click(w, Button(w, "prepareUninstall"));
                Check(prepares == 1 && Field<PackageStore>(w, "store").Selected == null && Field<ComboBox>(w, "installed").Items.Count == 0 &&
                    Field<LauncherBridge>(w, "bridge").Address == null && !Field<bool>(w, "connectionReady") && f.Http.Writes.Count == writes &&
                    !w.IsVisible && Field<TextBox>(w, "uninstallResultText").Text.Contains("Removed files: 5") &&
                    Field<TextBox>(w, "uninstallResultText").Text.Contains("Windows Settings") && Field<Expander>(w, "uninstallPanel").IsExpanded,
                    "successful cleanup kept stale package/connection, auto-uninstalled, or omitted explicit next steps");
                string result = Field<TextBox>(w, "uninstallResultText").Text;
                Field<ComboBox>(w, "languages").SelectedIndex = 1; Drain();
                Check(Field<Expander>(w, "uninstallPanel").IsExpanded && Field<TextBox>(w, "uninstallResultText").Text == result && prepares == 1,
                    "language change discarded cleanup evidence or repeated removal");
                Console.WriteLine("PASS WINDOW shared uninstall preparation reloads committed package state, detaches helper and reports Windows uninstall as a separate step (inert service only)");
            }
            foreach (bool throws in new[] { false, true }) using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); int prepares = 0, writes = f.Http.Writes.Count;
                f.Http.Status["launch"] = new Dictionary<string, object> { { "current", true }, { "running", true }, { "stalled", true }, { "message", "Fixture stalled worker" } };
                Refresh(w); Set(w, "uninstallConfirmOverride", new Func<string, bool>(message => true));
                Set(w, "uninstallPrepareOverride", new Func<string, string, CancellationToken, Task<UninstallResult>>((manager, helper, c) => {
                    prepares++;
                    if (throws) throw new IOException("Fixture cleanup report could not be completed");
                    return Task.FromResult(new UninstallResult { TimedOut = true, RemovedFiles = 0,
                        Message = "Fixture deadline reached", RetainedReasons = new List<string> { "Fixture active OpenXR package and busy startup retained" },
                        ReportPath = Path.Combine(manager, "uninstall-report.txt") });
                }));
                Check(Button(w, "prepareUninstall").IsEnabled, "busy backend prevented native cleanup from explaining its guarded result");
                Click(w, Button(w, "prepareUninstall"));
                Check(prepares == 1 && Field<PackageStore>(w, "store").Selected != null && f.Http.Writes.Count == writes &&
                    Field<LauncherBridge>(w, "bridge").Address == null && Field<bool>(w, "troubleshootingVisible") &&
                    Field<Expander>(w, "processRecoveryPanel").IsExpanded && Button(w, "processRecoveryScan").IsEnabled &&
                    Field<TextBox>(w, "uninstallResultText").Text.Contains(throws ? "could not be completed" : "OpenXR package and busy startup retained") &&
                    !Field<TextBox>(w, "uninstallResultText").Text.Contains(new Strings()["uninstallReady"]),
                    "failed/partial uninstall preparation claimed full removal, mutated helper or hid recovery/retention details");
                Console.WriteLine("PASS WINDOW busy/partial/failed uninstall preparation preserves packages and exposes independent recovery with honest retained reasons (inert service only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; var report = RecoveryFixture(); int scans = 0, stops = 0; string confirmation = null;
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "launch" }, { "running", true } }; Invoke(w, "ShowStatus");
                Set(w, "processRecoveryScanOverride", new Func<CancellationToken, Task<RecoveryReport>>(c => { scans++; return Task.FromResult(report); }));
                Set(w, "processRecoveryStopOverride", new Func<RecoveryReport, IEnumerable<int>, CancellationToken, Task<RecoveryReport>>((scan, pids, c) => {
                    stops++; Check(Object.ReferenceEquals(scan, report) && pids.OrderBy(x => x).SequenceEqual(new[] { 101, 202 }), "recovery stop changed confirmed identities or included protected rows");
                    var result = RecoveryFixture(); result.Candidates[0].Outcome = "Stopped"; result.Candidates[1].Outcome = "Failed";
                    result.Candidates[1].Reason = "Fixture access denied after revalidation"; return Task.FromResult(result);
                }));
                Check(!Field<Expander>(w, "processRecoveryPanel").IsExpanded && Button(w, "processRecoveryScan").IsEnabled,
                    "recovery cluttered setup or requires a connected/idle backend");
                Invoke(w, "ShowPage", true, false); Field<Expander>(w, "processRecoveryPanel").IsExpanded = true;
                Click(w, Button(w, "processRecoveryScan"));
                var choices = Tree(Field<StackPanel>(w, "processRecoveryRows")).OfType<CheckBox>().ToArray();
                Check(scans == 1 && f.Http.Writes.Count == 0 && Field<LauncherBridge>(w, "bridge").Address == null && choices.Length == 3 && choices.All(x => x.IsChecked != true),
                    "scan attached a helper, changed it, hid candidates or automatically selected processes");
                Check(!choices.Single(x => ((RecoveryCandidate)x.Tag).Pid == 303).IsEnabled && !Button(w, "processRecoveryStop").IsEnabled,
                    "protected runtime process was selectable or empty selection could stop");
                Check(Tree(Field<StackPanel>(w, "processRecoveryRows")).OfType<TextBlock>().Any(x => x.Text.Contains(@"C:\fixture\python\pythonw.exe")), "scan omitted executable identity");
                Check(!Tree(Field<StackPanel>(w, "processRecoveryRows")).OfType<TextBlock>().Any(x => x.Text.Contains("private-command-line-token")), "scan exposed raw command-line data");
                choices.Single(x => ((RecoveryCandidate)x.Tag).Pid == 101).IsChecked = true;
                Field<ComboBox>(w, "languages").SelectedIndex = 1; Drain();
                choices = Tree(Field<StackPanel>(w, "processRecoveryRows")).OfType<CheckBox>().ToArray();
                Check(Field<Expander>(w, "processRecoveryPanel").IsExpanded && choices.Count(x => x.IsChecked == true) == 1 && scans == 1,
                    "language change lost explicit process selection or silently rescanned");
                Set(w, "processRecoveryConfirmOverride", new Func<string, bool>(message => { confirmation = message; return false; }));
                Click(w, Button(w, "processRecoveryStop"));
                Check(stops == 0 && confirmation.Contains("PID 101") && confirmation.Contains("2026-10-06T19:00:00Z") && confirmation.Contains("Steam") && !confirmation.Contains("PID 303"),
                    "declined confirmation stopped a process or did not show precise selected identity and effect");
                choices.Single(x => ((RecoveryCandidate)x.Tag).Pid == 202).IsChecked = true;
                Set(w, "processRecoveryConfirmOverride", new Func<string, bool>(message => { confirmation = message; return true; }));
                Click(w, Button(w, "processRecoveryStop"));
                var zh = new Strings { Language = "zh-Hans" };
                Check(stops == 1 && confirmation.Contains("PID 101") && confirmation.Contains("PID 202") && !confirmation.Contains("PID 303") &&
                    Field<TextBlock>(w, "processRecoveryState").Text.Contains(zh["processRecoveryPartial"]), "partial recovery was reported as complete or changed the selection");
                Check(!Field<bool>(w, "connectionReady") && Field<LauncherBridge>(w, "bridge").Address == null && f.Http.Writes.Count == 0 && f.Http.Launches == 0 &&
                    !Button(w, "processRecoveryStop").IsEnabled && Button(w, "retryConnection").IsEnabled, "recovery auto-connected/launched or reused a consumed scan");
                Check(Tree(Field<StackPanel>(w, "processRecoveryRows")).OfType<TextBlock>().Any(x => x.Text.Contains("Fixture access denied")), "partial stop error omitted from its row");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW process recovery works disconnected/busy, starts unchecked, protects rows, confirms exact selection, retains partial results and requires explicit reconnect (inert service only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; int stops = 0;
                Set(w, "processRecoveryScanOverride", new Func<CancellationToken, Task<RecoveryReport>>(c => { throw new InvalidOperationException("Fixture Windows permission declined"); }));
                Set(w, "processRecoveryStopOverride", new Func<RecoveryReport, IEnumerable<int>, CancellationToken, Task<RecoveryReport>>((scan, ids, c) => { stops++; throw new Exception("must not stop"); }));
                Click(w, Button(w, "processRecoveryScan"));
                Check(stops == 0 && Field<TextBox>(w, "details").Text.Contains("permission declined") && !Button(w, "processRecoveryStop").IsEnabled &&
                    Button(w, "processRecoveryScan").IsEnabled && f.Http.Writes.Count == 0, "failed scan hid retry or enabled a stop");
                Set(w, "processRecoveryScanOverride", new Func<CancellationToken, Task<RecoveryReport>>(c => { var cancelled = RecoveryFixture(); cancelled.Cancelled = true; return Task.FromResult(cancelled); }));
                Click(w, Button(w, "processRecoveryScan"));
                Check(!Button(w, "processRecoveryStop").IsEnabled && !Field<bool>(w, "processRecoveryFresh") && stops == 0,
                    "cancelled scan granted stop eligibility");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW failed/cancelled elevation scan cannot stop processes and leaves visible retry (inert service only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); int stopped = 0; int writesBefore = f.Http.Writes.Count;
                Set(w, "processRecoveryScanOverride", new Func<CancellationToken, Task<RecoveryReport>>(c => Task.FromResult(RecoveryFixture())));
                Set(w, "processRecoveryStopOverride", new Func<RecoveryReport, IEnumerable<int>, CancellationToken, Task<RecoveryReport>>((scan, ids, c) => {
                    stopped++; throw new IOException("Fixture recovery result could not be read after stop request");
                }));
                Set(w, "processRecoveryConfirmOverride", new Func<string, bool>(message => true));
                Click(w, Button(w, "processRecoveryScan"));
                Tree(Field<StackPanel>(w, "processRecoveryRows")).OfType<CheckBox>().Single(x => ((RecoveryCandidate)x.Tag).Pid == 101).IsChecked = true;
                Click(w, Button(w, "processRecoveryStop"));
                Check(stopped == 1 && Field<LauncherBridge>(w, "bridge").Address == null && !Field<bool>(w, "connectionReady") &&
                    Field<TextBox>(w, "details").Text.Contains("could not be read") && Button(w, "retryConnection").IsEnabled &&
                    !Button(w, "processRecoveryStop").IsEnabled && f.Http.Writes.Count == writesBefore,
                    "uncertain stop result retained stale attachment, retried a stop or lost error/reconnect");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW uncertain stop result invalidates attachment and consumed selection without auto-reconnect (inert service only)");
            }
            foreach (bool running in new[] { true, false }) using (var f = new Fixture(root))
            {
                var w = f.Window;
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "launch" }, { "running", running }, { "error", !running },
                    { "message", "Fixture attached launch awaiting Play" }, { "code", running ? null : (object)4 }, { "output", "Fixture attached launch failed before restart" } };
                Set(w, "status", new Dictionary<string, object>());
                Load(w);
                string feedback = Field<TextBlock>(w, "operationText").Text;
                Check(feedback.Contains(running ? "awaiting Play" : "failed before restart"), "startup discovery concealed existing backend job");
                if (!running) Check(Field<Expander>(w, "feedbackPanel").IsExpanded && Field<TextBox>(w, "details").Text.Contains("failed before restart"), "startup failed job lost its details");
                Refresh(w); Check(Field<TextBlock>(w, "operationText").Text == feedback, "unchanged startup job changed feedback repeatedly");
                Console.WriteLine("PASS WINDOW restart displays attached " + (running ? "running" : "failed") + " launch instead of discovery feedback (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowGameSettings = true;
                string launcher = Path.Combine(f.Store.Root, "chosen-game", "launcher.exe"); Directory.CreateDirectory(Path.GetDirectoryName(launcher)); File.WriteAllText(launcher, "Inert choice fixture; never execute.");
                Await(w, "ChooseLauncher", launcher, CancellationToken.None);
                Check(f.Http.GameSettingsWrites == 0 && new PackageStore(f.Store.Root).State.pendingLauncherPath == launcher, "disconnected native choice was applied or lost instead of queued durably");
                Connect(w);
                Check(f.Http.GameSettingsWrites == 1 && f.Store.State.pendingLauncherPath == null && new PackageStore(f.Store.Root).State.pendingLauncherPath == null, "confirmed native choice did not consume its pending marker");
                f.Http.Status["game"] = new Dictionary<string, object> { { "saved", true }, { "mode", "manual" }, { "launcher", "" }, { "problem", "" } };
                Json.Save(f.Http.SettingsFile, new { gameStart = "manual", gameLauncher = "" });
                Connect(w);
                Check(f.Http.GameSettingsWrites == 1 && Json.Text(Json.Child(f.Http.Status, "game"), "mode") == "manual" && Field<TextBlock>(w, "gameHint").Text == new Strings()["gameManualSaved"], "later developer manual choice was overwritten by historical native path");
                Check(Field<TextBlock>(w, "gamePath").Text == new Strings()["manualStart"], "manual helper mode still displayed stale native launcher path");
                Await(w, "ChooseLauncher", launcher, CancellationToken.None);
                Check(f.Http.GameSettingsWrites == 2 && f.Store.State.pendingLauncherPath == null, "a new explicit native choice could not replace manual mode once");
                Console.WriteLine("PASS WINDOW durable native path intent applies once, preserves later helper preferences and accepts another deliberate choice (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowGameSettings = true;
                string launcher = Path.Combine(f.Store.Root, "restart-game", "launcher.exe"); Directory.CreateDirectory(Path.GetDirectoryName(launcher)); File.WriteAllText(launcher, "Inert restart fixture.");
                f.Store.State.launcherPath = launcher; f.Store.State.pendingLauncherPath = launcher; f.Store.Save();
                var restarted = new PackageStore(f.Store.Root); Set(w, "store", restarted);
                Set(w, "discovery", null); Set(w, "status", new Dictionary<string, object>());
                Load(w);
                Check(f.Http.GameSettingsWrites == 1 && restarted.State.pendingLauncherPath == null && Json.Text(Json.Child(f.Http.Status, "game"), "launcher") == launcher, "restart lost or repeated pending native game choice");
                Connect(w); Check(f.Http.GameSettingsWrites == 1, "reconnection repeated already confirmed native choice");
                Console.WriteLine("PASS WINDOW a pending native launcher choice survives state reload and is consumed once (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowGameSettings = true; f.Http.RejectGameSettings = true;
                string launcher = Path.Combine(f.Store.Root, "rejected-game", "launcher.exe"); Directory.CreateDirectory(Path.GetDirectoryName(launcher)); File.WriteAllText(launcher, "Inert retry fixture.");
                f.Store.State.launcherPath = launcher; f.Store.State.pendingLauncherPath = launcher; f.Store.Save();
                Click(w, Button(w, "retryConnection"));
                Check(f.Http.GameSettingsWrites == 1 && new PackageStore(f.Store.Root).State.pendingLauncherPath == launcher && Json.Text(Json.Child(f.Http.Status, "game"), "mode") == "manual", "rejected path choice was lost or silently applied");
                Check(Field<TextBox>(w, "details").Text.Contains("Fixture game choice rejected"), "rejected path choice has no visible recovery reason");
                f.Http.RejectGameSettings = false; Click(w, Button(w, "retryConnection"));
                Check(f.Http.GameSettingsWrites == 2 && f.Store.State.pendingLauncherPath == null, "path retry failed to consume confirmed pending intent");
                Console.WriteLine("PASS WINDOW rejected native path stays pending across disk reload and succeeds only after explicit retry (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowGameSettings = true;
                string library = Path.Combine(f.Store.Root, "steam-library"), install = Path.Combine(library, "steamapps", "common", "Wuthering Waves");
                string launcher = Path.Combine(install, "Wuthering Waves.exe"), shipping = Path.Combine(install, "Client", "Binaries", "Win64", "Client-Win64-Shipping.exe");
                Directory.CreateDirectory(Path.GetDirectoryName(shipping));
                File.WriteAllText(launcher, "Inert Steam bootstrap; never execute."); File.WriteAllText(shipping, "Inert game; never execute.");
                File.WriteAllText(Path.Combine(library, "steamapps", "appmanifest_3513350.acf"), "\"AppState\" { \"appid\" \"3513350\" \"installdir\" \"Wuthering Waves\" }");
                string official = Path.Combine(f.Store.Root, "official-game", "launcher.exe"); Directory.CreateDirectory(Path.GetDirectoryName(official)); File.WriteAllText(official, "Inert official launcher.");
                Set(w, "gameChoicesOverride", new Func<CancellationToken, Task<GameDiscovery.Result>>(c => Task.FromResult(new GameDiscovery.Result {
                    Message = "gameMultiple", Choices = new List<GameDiscovery.Choice> {
                        new GameDiscovery.Choice { Mode = "launcher", Path = official }, new GameDiscovery.Choice { Mode = "steam", Path = launcher } } })));
                Click(w, Button(w, "browse"));
                Check(Field<StackPanel>(w, "gameLocationOptions").Visibility == Visibility.Visible && Field<ComboBox>(w, "gameLocations").Items.Count == 2, "Change did not expose both launch routes");
                Check(!Button(w, "useGameLocation").IsEnabled && f.Http.GameSettingsWrites == 0 && f.Store.State.pendingLauncherPath == null, "opening ambiguous choices applied a route");
                Field<ComboBox>(w, "gameLocations").SelectedIndex = 1;
                Click(w, Button(w, "useGameLocation"));
                Check(f.Http.GameSettingsWrites == 0 && new PackageStore(f.Store.Root).State.pendingLauncherPath == launcher, "disconnected Steam selection not retained durably");
                var restarted = new PackageStore(f.Store.Root); Set(w, "store", restarted);
                Set(w, "discovery", null); Set(w, "status", new Dictionary<string, object>()); Load(w);
                Check(f.Http.GameSettingsWrites == 1 && restarted.State.pendingLauncherPath == null && Json.Text(Json.Child(f.Http.Status, "game"), "mode") == "steam", "reloaded choice did not post Steam mode exactly once");
                Check(Json.Text(Json.Child(f.Http.Status, "game"), "launcher") == launcher && Field<TextBlock>(w, "gameHint").Text == new Strings()["gameSteamSaved"], "Steam path or explanation incorrect");
                Connect(w); Check(f.Http.GameSettingsWrites == 1, "Steam selection repeated on reconnect");
                Await(w, "ChooseLauncher", official, CancellationToken.None);
                Check(f.Http.GameSettingsWrites == 2 && Json.Text(Json.Child(f.Http.Status, "game"), "mode") == "launcher", "explicit switch back to official kept Steam mode");
                Check(f.Http.Launches == 0, "choosing installation launched the game");
                Console.WriteLine("PASS WINDOW explicit Steam/official picker, disconnected persistence and one-time reloaded Steam selection (inert files and fake HTTP only)");
            }
            foreach (bool freshInstall in new[] { false, true })
            using (var f = new Fixture(root, true, true))
            {
                var w = f.Window; f.Http.AllowGameSettings = true;
                f.A.release.created = "2026-10-04T00:00:00Z";
                var versions = Field<ComboBox>(w, "releases"); versions.Items.Clear();
                versions.Items.Add(f.B.release); versions.Items.Add(f.A.release); versions.SelectedItem = f.B.release;
                if (freshInstall)
                {
                    f.Store.State.installed.Clear(); f.Store.State.selected = null; f.Store.State.previous = null; f.Store.Save();
                    versions.SelectedItem = f.A.release; Invoke(w, "PopulateInstalled"); Invoke(w, "ShowStatus");
                }
                else Connect(w);
                string install = Path.Combine(f.Store.Root, "steamapps", "common", "Wuthering Waves");
                string bootstrap = Path.Combine(install, "Wuthering Waves.exe");
                string shipping = Path.Combine(install, "Client", "Binaries", "Win64", "Client-Win64-Shipping.exe");
                Directory.CreateDirectory(Path.GetDirectoryName(shipping)); File.WriteAllText(bootstrap, "Inert bootstrap."); File.WriteAllText(shipping, "Inert shipping.");
                File.WriteAllText(Path.Combine(f.Store.Root, "steamapps", "appmanifest_3513350.acf"), "\"AppState\" { \"appid\" \"3513350\" \"installdir\" \"Wuthering Waves\" }");
                f.Http.RejectGameSettings = true; // An older helper cannot understand Steam.
                Await(w, "ChooseLauncher", bootstrap, CancellationToken.None);
                Check(f.Http.GameSettingsWrites == 0 && f.Store.State.pendingLauncherPath == bootstrap, "Steam selection contacted old/no helper or lost pending intent");
                Check(versions.SelectedItem == (freshInstall ? f.A.release : f.B.release) && f.Store.Selected?.release.id == (freshInstall ? null : f.B.release.id),
                    "pending Steam changed the version choice before the player updated");
                Check(Field<TextBlock>(w, "gameHint").Text == new Strings()["gameSteamUpdateRequired"], "pending upgrade explanation missing");
                if (!freshInstall)
                {
                    Check(Field<bool>(w, "connectionReady") && Field<Border>(w, "connectionPanel").Visibility == Visibility.Collapsed, "valid old helper presented as disconnected");
                    Check(Json.Text(Json.Child(f.Http.Status, "game"), "mode") == "manual", "old helper settings were changed before update");
                    var restarted = new PackageStore(f.Store.Root); Set(w, "store", restarted);
                    typeof(HelperHttp).GetField("store", PrivateInstance).SetValue(f.Http, restarted);
                    Set(w, "discovery", null); Connect(w);
                    Check(f.Http.GameSettingsWrites == 0 && restarted.State.pendingLauncherPath == bootstrap && Field<bool>(w, "connectionReady"), "pending Steam restart treated old helper as failed connection");
                    versions.SelectedItem = f.B.release; Field<CheckBox>(w, "risk").IsChecked = true;
                    Check(!Field<Button>(w, "launchButton").IsEnabled, "unsupported old package could launch with pending Steam choice");
                    versions.SelectedItem = f.A.release;
                }
                f.Http.RejectGameSettings = false;
                if (freshInstall) { Field<CheckBox>(w, "compatible").IsChecked = true; Click(w, Field<Button>(w, "launchButton")); }
                else
                {
                    // A test build is installed from the troubleshooting version list.
                    Set(w, "confirmationOverride", new Func<string, bool>(key => key == "installVersionConfirm"));
                    Click(w, Button(w, "installVersion"));
                }
                var applied = Field<PackageStore>(w, "store");
                Check(applied.Selected.release.id == f.A.release.id && f.Http.GameSettingsWrites == 1 && Json.Text(Json.Child(f.Http.Status, "game"), "mode") == "steam", "new package did not apply Steam intent exactly once");
                Check(applied.State.pendingLauncherPath == null && new PackageStore(applied.Root).State.pendingLauncherPath == null, "confirmed Steam intent remained queued");
                Check(f.Http.Launches == 0 && f.Http.RiskAcknowledgements == 0, "installation launched or acknowledged launch automatically");
                Connect(w); Check(f.Http.GameSettingsWrites == 1, "post-update reconnect reapplied Steam choice");
                Console.WriteLine("PASS WINDOW " + (freshInstall ? "fresh Steam choose/install/launch separation" : "old helper stays connected while Steam waits for package update") + " (inert ZIP/paths and fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); f.Http.Status["gameRunning"] = true;
                var capture = Json.Child(f.Http.Status, "recording"); var sources = Json.Child(capture, "sources");
                sources["steamvr"] = false; sources["simulator"] = true; Refresh(w);
                Field<ComboBox>(w, "source").SelectedIndex = 1;
                Check(!Button(w, "recordStart").IsEnabled && Field<TextBlock>(w, "recordingState").Text == new Strings()["recordUnavailable"], "missing selected SteamVR recorder accepted");
                Field<ComboBox>(w, "source").SelectedIndex = 2;
                Check(Button(w, "recordStart").IsEnabled && Field<TextBlock>(w, "recordingState").Text == new Strings()["recordReady"], "available simulator source ignored or live readiness overstated");
                sources["simulator"] = false; sources["steamvr"] = true; Refresh(w);
                Check(!Button(w, "recordStart").IsEnabled, "missing selected simulator recorder accepted");
                Field<ComboBox>(w, "source").SelectedIndex = 0; Check(Button(w, "recordStart").IsEnabled, "automatic source ignored available recorder");
                sources["steamvr"] = false; Refresh(w); Check(!Button(w, "recordStart").IsEnabled, "automatic source accepted no packaged recorders");
                Check(f.Http.RecordStarts == 0, "source discovery started actual capture");
                Console.WriteLine("PASS WINDOW recording source changes refresh capability gates and defer live-source confirmation (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; var releaseChoices = Field<ComboBox>(w, "releases");
                Check(releaseChoices.Items.Count > 1, "language fixture needs at least two catalog choices");
                releaseChoices.SelectedIndex = releaseChoices.Items.Count - 1;
                string selectedRelease = ((Release)releaseChoices.SelectedItem).id;
                Field<ComboBox>(w, "installed").SelectedItem = f.A;
                Field<ComboBox>(w, "source").SelectedIndex = 2; Field<ComboBox>(w, "fps").SelectedIndex = 2;
                Field<ComboBox>(w, "size").SelectedIndex = 2; Field<ComboBox>(w, "purpose").SelectedIndex = 1;
                Field<CheckBox>(w, "compatible").IsChecked = true; Field<CheckBox>(w, "risk").IsChecked = true;
                Field<Expander>(w, "advancedPanel").IsExpanded = true; Invoke(w, "ShowPage", true, false);
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "check" }, { "running", false }, { "error", true }, { "code", 1 }, { "output", "Fixture readiness failure retained across languages" } };
                Invoke(w, "ShowStatus");
                string evidence = Field<TextBox>(w, "details").Text;
                Check(evidence.Contains("Fixture readiness failure"), "fixture backend error was not presented");
                foreach (int language in new[] { 1, 0 })
                {
                    Field<ComboBox>(w, "languages").SelectedIndex = language; Drain();
                    Check(((Release)Field<ComboBox>(w, "releases").SelectedItem).id == selectedRelease, "language changed release selection");
                    Check(((Installed)Field<ComboBox>(w, "installed").SelectedItem).folder == f.A.folder, "language changed recovery row");
                    Check(Field<ComboBox>(w, "source").SelectedIndex == 2 && Field<ComboBox>(w, "fps").SelectedIndex == 2 && Field<ComboBox>(w, "size").SelectedIndex == 2 && Field<ComboBox>(w, "purpose").SelectedIndex == 1, "language changed recording options");
                    Check(Field<CheckBox>(w, "compatible").IsChecked == true && Field<CheckBox>(w, "risk").IsChecked == true, "language lost consent");
                    Check(Field<bool>(w, "troubleshootingVisible") && Field<Expander>(w, "advancedPanel").IsExpanded, "language changed page or update state");
                    Check(Field<TextBox>(w, "details").Text == evidence, "language lost backend error details");
                    string code = language == 1 ? "zh-Hans" : "en";
                    Check(new PackageStore(f.Store.Root).State.language == code, "language event did not save the selected language");
                    Check(Convert.ToString(Button(w, "repair").Content) == new Strings { Language = code }["repairFiles"], "controls did not actually translate");
                    Offscreen(w);
                }
                Console.WriteLine("PASS WINDOW language events retain selections, capture options, consent, tab and error evidence (EN -> zh -> EN)");
            }
            using (var f = new Fixture(root))
            {
                Connect(f.Window);
                File.WriteAllText(Path.Combine(f.Store.Folder(f.A), "app/dev/wuwa_player.py"), "damaged old fixture");
                Field<ComboBox>(f.Window, "installed").SelectedItem = f.A;
                Click(f.Window, Button(f.Window, "repair"));
                Check(f.Store.Selected.release.id == f.A.release.id && f.Store.Selected.folder != f.A.folder, "repair did not rebuild the chosen inactive version");
                PackageStore.Verify(f.Store.Folder(f.Store.Selected), f.A.release, CancellationToken.None);
                Check(f.Store.State.previous == f.B.folder && Directory.Exists(f.Store.Folder(f.B)), "repair lost the previously active version");
                Click(f.Window, Button(f.Window, "useVersion"));
                Check(f.Store.State.previous == f.B.folder, "reconnecting the current version destroyed rollback");
                Check(f.Downloads.Requests == 0 && f.Http.Stops == 2, "repair/reconnect did not use only verified local files and fixture helper stops");
                Console.WriteLine("PASS WINDOW repair click rebuilds the chosen version; reconnect click preserves rollback (local cache and fake HTTP only)");
            }
            using (var f = new Fixture(root, false))
            {
                Check(!Field<Button>(f.Window, "launchButton").IsEnabled, "fresh setup enabled an unconfirmed install or launch");
                foreach (string key in new[] { "recordStart", "recordStop", "repair", "useVersion", "remove", "rollback" }) Check(!Button(f.Window, key).IsEnabled, "empty setup enabled " + key);
                Field<CheckBox>(f.Window, "compatible").IsChecked = true;
                Check(Field<Button>(f.Window, "launchButton").IsEnabled, "compatibility checkbox did not enable installation");
                Field<CheckBox>(f.Window, "risk").IsChecked = true;
                Check(Field<Button>(f.Window, "launchButton").IsEnabled && Convert.ToString(Field<Button>(f.Window, "launchButton").Content) == "Install VR", "primary action must offer install, not launch, on first use");
                Check(Field<Button>(f.Window, "cancelButton").Visibility == Visibility.Collapsed, "idle setup displays cancellation");
                // Every language, longest strings included; English last so later checks start from it.
                foreach (int language in Enumerable.Range(1, Strings.Codes.Length - 1).Concat(new[] { 0 }))
                {
                    Field<ComboBox>(f.Window, "languages").SelectedIndex = language; Drain();
                    var visual = (FrameworkElement)f.Window.Content;
                    visual.Measure(new Size(720, 641)); visual.Arrange(new Rect(0, 0, 720, 641)); visual.UpdateLayout();
                    var notice = Field<TextBlock>(f.Window, "riskNotice"); var consent = Field<CheckBox>(f.Window, "compatible");
                    var page = Field<ScrollViewer>(f.Window, "setupPage");
                    var group = notice.Parent as StackPanel;
                    Check(group != null && consent.Parent == group && group.Children.IndexOf(notice) < group.Children.IndexOf(consent),
                        "first-install risk text is not adjacent before its checkbox");
                    foreach (var element in new FrameworkElement[] { notice, consent })
                    {
                        var at = element.TransformToAncestor(page).Transform(new Point(0, 0));
                        Check(at.Y >= 0 && at.Y + element.ActualHeight <= page.ViewportHeight,
                            "minimum-size first-install risk or consent is below the fold in language " + language);
                    }
                }
                Offscreen(f.Window);
                Console.WriteLine("PASS WINDOW fresh setup gates actions and keeps adjacent risk/consent visible at 720x641 content in all ten languages");
            }
            using (var f = new Fixture(root))
            {
                // Reuse only the tiny inert ZIP in cache, but start without an installed selection.
                f.Store.State.installed.Clear(); f.Store.State.selected = null; f.Store.State.previous = null; f.Store.Save();
                var versions = Field<ComboBox>(f.Window, "releases"); versions.Items.Clear(); versions.Items.Add(f.A.release); versions.SelectedIndex = 0;
                Invoke(f.Window, "PopulateInstalled"); Invoke(f.Window, "ShowStatus");
                Field<CheckBox>(f.Window, "compatible").IsChecked = true;
                Click(f.Window, Field<Button>(f.Window, "launchButton"));
                Check(f.Store.Selected.release.id == f.A.release.id, "primary install did not install selected package");
                Check(Convert.ToString(Field<Button>(f.Window, "launchButton").Content) == "Launch in VR", "installed primary did not become launch");
                Check(Field<Button>(f.Window, "launchButton").IsEnabled && Field<CheckBox>(f.Window, "risk").IsChecked == true && f.Http.RiskAcknowledgements == 0,
                    "explicit combined install consent was lost or installation acknowledged/launched remotely");
                Check(f.Downloads.Requests == 0, "first install ignored verified local ZIP");
                Console.WriteLine("PASS WINDOW first-use primary installs a verified cached ZIP, then becomes Launch without starting a game");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w);
                f.Http.Status["openxr"] = new Dictionary<string, object> { { "name", "SteamVR" }, { "available", true }, { "canHeadset", true }, { "canSimulator", true }, { "manifest", "fixture-headset.json" } };
                Refresh(w);
                Check(!Button(w, "useHeadset").IsEnabled && Convert.ToString(Button(w, "useHeadset").Content).Contains("Current"), "headset current state offers a no-op");
                Check(Button(w, "useSimulator").IsEnabled, "available bundled simulator cannot be chosen");
                Set(w, "confirmationOverride", new Func<string, bool>(key => false));
                Click(w, Button(w, "useSimulator"));
                Check(f.Http.RuntimeChanges == 0 && Field<TextBlock>(w, "operationText").Text == "No changes made.", "declined runtime switch changed anything or hid cancellation");
                Set(w, "confirmationOverride", new Func<string, bool>(key => true));
                Click(w, Button(w, "useSimulator"));
                Check(f.Http.RuntimeChanges == 1 && !Button(w, "useSimulator").IsEnabled && Button(w, "useHeadset").IsEnabled, "simulator selection did not update both buttons");
                Check(Field<TextBlock>(w, "operationText").Text.Contains("Fixture runtime changed."), "runtime result hidden behind generic completion");
                Click(w, Button(w, "useHeadset"));
                Check(f.Http.RuntimeChanges == 2 && !Button(w, "useHeadset").IsEnabled, "headset restore did not update controls");
                Field<CheckBox>(w, "risk").IsChecked = true;
                Field<CheckBox>(w, "compatible").IsChecked = true;
                Check(Field<Button>(w, "launchButton").IsEnabled && Button(w, "repair").IsEnabled && Button(w, "useSimulator").IsEnabled,
                    "idle fixture did not make launch, recovery and runtime actions available before activity");
                foreach (string activity in new[] { "gameRunning", "injectorRunning" })
                {
                    f.Http.Status[activity] = true; Refresh(w);
                    Check(!Button(w, "useSimulator").IsEnabled && Field<TextBlock>(w, "runtimeHint").Text.Contains("Close WuWa"), "unsafe runtime choice is not visibly blocked for " + activity);
                    foreach (string key in new[] { "launch", "repair", "useVersion", "remove", "rollback", "restore", "reset" })
                        Check(!Button(w, key).IsEnabled, activity + " left " + key + " enabled");
                    f.Http.Status[activity] = false;
                }
                Json.Child(f.Http.Status, "openxr")["canSimulator"] = false; Refresh(w);
                Check(!Button(w, "useSimulator").IsEnabled && Button(w, "launch").IsEnabled, "missing optional simulator capability enabled its switch or blocked the valid headset");
                Click(w, Button(w, "check"));
                Check(f.Http.ReadinessChecks == 1 && Field<TextBlock>(w, "operationText").Text.Contains("not applied yet") && Field<Expander>(w, "feedbackPanel").IsExpanded, "readiness result is hidden or conflated with headset success");
                f.Http.Status["openxr"] = new Dictionary<string, object> { { "name", "" }, { "available", false }, { "manifest", "" }, { "canHeadset", false }, { "canSimulator", true } }; Refresh(w);
                Check(Button(w, "useSimulator").IsEnabled && !Button(w, "useHeadset").IsEnabled &&
                    Field<TextBlock>(w, "runtime").Text == new Strings()["runtimeMissingSimulator"], "fresh PC lacks a supported simulator recovery action");
                Click(w, Button(w, "useSimulator"));
                var runtimeRequest = Json.Read<Dictionary<string, object>>(f.Http.RuntimeBody);
                Check(runtimeRequest.ContainsKey("expectedActive") && Json.Text(runtimeRequest, "expectedActive") == "" && f.Http.RuntimeChanges == 3,
                    "first runtime registration lost its explicit empty expectedActive guard");
                Json.Child(f.Http.Status, "openxr")["isBundledSimulator"] = false; Refresh(w);
                Check(Button(w, "useSimulator").IsEnabled && Field<TextBlock>(w, "runtime").Text.Contains(new Strings()["runtimeOtherSimulator"]), "foreign simulator conceals package switch");
                Check(!Button(w, "launch").IsEnabled && Field<TextBlock>(w, "runtimeHint").Text.Contains("another package"), "foreign simulator still allows launch or lacks recovery instruction");
                Click(w, Button(w, "useSimulator"));
                Check(Button(w, "launch").IsEnabled, "explicit current simulator selection did not recover launch readiness");
                Console.WriteLine("PASS WINDOW headset/simulator roundtrip, decline, capability/activity gates and visible readiness result (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowLaunch = true; f.Http.Status["riskAcknowledged"] = true; Connect(w);
                Check(Button(w, "launch").IsEnabled, "valid independent headset did not enable launch");
                // Change only the server state after enablement: action must re-read
                // runtime readiness before even writing the risk acknowledgement.
                f.Http.Status["openxr"] = new Dictionary<string, object> { { "available", true }, { "isSimulator", true }, { "isBundledSimulator", false } };
                Click(w, Button(w, "launch"));
                Check(f.Http.Launches == 0 && f.Http.RiskAcknowledgements == 0 && !Button(w, "launch").IsEnabled &&
                    Field<TextBlock>(w, "operationText").Text.Contains("another package"), "runtime change after enablement bypassed action guard");
                f.Http.Status["openxr"] = new Dictionary<string, object> { { "available", false }, { "name", "Broken headset" } }; Refresh(w);
                Check(!Button(w, "launch").IsEnabled && Button(w, "repair").IsEnabled, "missing library allows launch or prevents package repair");
                Console.WriteLine("PASS WINDOW runtime rechecked at click, missing library blocks launch, repair remains available (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w);
                // Dated far ahead so it stays newer than every real entry in the shipped catalog.
                var newer = new Release { id = "beta-1.1.0", displayName = "1.1.0 beta", channel = "beta", gameVersion = "3.7", published = "2099-01-01T00:00:00Z" };
                Field<Catalog>(w, "catalog").releases.Add(newer); Field<ComboBox>(w, "releases").Items.Add(newer); Refresh(w);
                Check(Button(w, "updatePackage").Visibility == Visibility.Visible &&
                    Convert.ToString(Button(w, "updatePackage").Content) == String.Format(new Strings()["updatePackageTo"], "1.1.0 beta") &&
                    f.Store.Selected.release.id == f.B.release.id, "VR package update is hidden or silently migrated rollback selection");
                Check(Invoke(w, "AutoPackageUpdate") == null, "a test build installed from a candidate bundle was offered an automatic update");
                Await(w, "AutoUpdatePackage");
                Check(f.Store.Selected.release.id == f.B.release.id && f.Downloads.Requests == 0 && f.Http.Launches == 0, "a test build was replaced automatically");
                Check(Convert.ToString(Button(w, "launch").Content) == new Strings()["launch"], "an available update replaced Play");
                Console.WriteLine("PASS WINDOW step 02 names the VR package update; test builds are never replaced automatically");
            }
            foreach (string state in new[] { "idle", "gameRunning", "alreadyInstalled", "otherGameVersion" })
            using (var f = new Fixture(root, publicBetas: true))
            {
                var w = f.Window;
                // B (public beta) is in use; C is a newer public beta in the list and the download cache.
                var c = f.Package("c", "2099-01-01T00:00:00Z");
                if (state == "otherGameVersion") c.gameVersion = "3.8";
                if (state == "alreadyInstalled") { f.Store.Install(Path.Combine(f.Store.Cache, c.sha256 + ".zip"), c, CancellationToken.None); f.Store.Select(f.B); }
                Field<Catalog>(w, "catalog").releases.Add(c);
                Connect(w);
                if (state == "gameRunning") { f.Http.Status["gameRunning"] = true; Refresh(w); }
                int installedBefore = f.Store.State.installed.Count;
                Await(w, "AutoUpdatePackage");
                if (state == "idle")
                {
                    Check(f.Store.Selected.release.id == c.id && f.Store.State.previous == f.B.folder && f.Downloads.Requests == 0 && f.Http.Launches == 0,
                        "newer public package was not installed while idle, lost the previous one, or launched");
                    Check(Field<TextBlock>(w, "operationText").Text == String.Format(new Strings()["packageAutoUpdated"], c.DisplayLabel, f.B.release.DisplayLabel) &&
                        Button(w, "rollbackPackage").Visibility == Visibility.Visible && Button(w, "updatePackage").Visibility == Visibility.Collapsed,
                        "automatic update did not explain itself or offer Back");
                }
                else
                {
                    Check(f.Store.Selected.release.id == f.B.release.id && f.Store.State.installed.Count == installedBefore && f.Http.Launches == 0,
                        state + ": package changed automatically");
                    Check(Button(w, "updatePackage").Visibility == Visibility.Visible, state + ": manual update not offered");
                    if (state == "gameRunning") Check(Field<TextBlock>(w, "operationText").Text == new Strings()["packageUpdateLater"], "deferred update not explained");
                }
                Await(w, "AutoUpdatePackage");
                Check(f.Http.Launches == 0 && f.Store.State.installed.Count(i => i.release.id == c.id) == (state == "idle" || state == "alreadyInstalled" ? 1 : 0),
                    state + ": automatic update repeated in one session");
                Console.WriteLine("PASS WINDOW automatic public package update: " + state + " (local cache and fake HTTP only)");
            }
            // An old installer on a new PC: the app was built with an older list, then reads the current one online.
            foreach (string state in new[] { "untouched", "picked", "installed" })
            using (var f = new Fixture(root, install: state == "installed", publicBetas: true))
            {
                var w = f.Window; var list = Field<ComboBox>(w, "releases");
                var body = File.ReadAllBytes(Path.GetFullPath(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "../../catalog.public.json")));
                var current = Json.Read<Catalog>(Encoding.UTF8.GetString(body)).releases.OrderByDescending(r => DateTimeOffset.Parse(r.published)).ToList();
                if (state != "installed")
                {
                    Set(w, "catalog", new Catalog { schema = 1, releases = current.Skip(2).ToList() });
                    list.Items.Clear(); foreach (var r in current.Skip(2)) list.Items.Add(r);
                    list.SelectedIndex = state == "picked" ? 1 : 0;
                }
                string before = ((Release)list.SelectedItem).id;
                Set(w, "repo", new RepoClient(new Tests.FixtureHttp(body)));
                var update = (Task)Invoke(w, "UpdateCatalog", CancellationToken.None, true);
                PumpUntil(() => update.IsCompleted, "catalog update"); update.GetAwaiter().GetResult();
                string after = ((Release)list.SelectedItem).id;
                Check(after == (state == "untouched" ? current[0].id : before), state + ": wrong version chosen after the online list: " + after);
                Console.WriteLine("PASS WINDOW version chosen after the online list: " + state + " (fake HTTP only)");
            }
            // Launch in VR offers a waiting package update once per version per session, and never blocks.
            // A package for another game version is offered too, with its own text (nobody should start the old one unaware).
            foreach (string state in new[] { "launchCurrent", "cancel", "updateFirst", "rolledBack", "testBuild", "otherGameLaunchCurrent", "otherGameUpdateFirst" })
            using (var f = new Fixture(root, publicBetas: state != "testBuild"))
            {
                var w = f.Window; f.Http.AllowLaunch = true; f.Http.Status["riskAcknowledged"] = true;
                var c = f.Package("c", "2099-01-01T00:00:00Z");
                bool otherGame = state.StartsWith("otherGame"), updateFirst = state == "updateFirst" || state == "otherGameUpdateFirst";
                if (otherGame) c.gameVersion = "9.9";
                if (state == "rolledBack") { f.Store.Install(Path.Combine(f.Store.Cache, c.sha256 + ".zip"), c, CancellationToken.None); f.Store.Select(f.B); }
                Field<Catalog>(w, "catalog").releases.Add(c);
                Connect(w);
                var asked = new List<string>();
                int answer = state == "cancel" ? -1 : updateFirst ? 1 : 0;
                Set(w, "choiceOverride", new Func<string, int>(key => { asked.Add(key); return answer; }));
                Click(w, Field<Button>(w, "launchButton"));
                bool offered = state == "launchCurrent" || state == "cancel" || updateFirst || otherGame;
                Check(asked.SequenceEqual(offered ? new[] { otherGame ? "launchPackageUpdateGame" : "launchPackageUpdate" } : new string[0]), state + ": wrong update offer " + String.Join(",", asked));
                Check(f.Http.Launches == (state == "cancel" ? 0 : 1), state + ": launch count " + f.Http.Launches);
                Check(f.Store.Selected.release.id == (updateFirst ? c.id : f.B.release.id) && f.Downloads.Requests == 0,
                    state + ": package after the offer");
                if (updateFirst) Check(f.Store.State.previous == f.B.folder, "update first lost the way back");
                if (state == "cancel") Check(Field<TextBlock>(w, "operationText").Text == new Strings()["notChanged"], "cancelled offer not explained");
                if (state == "launchCurrent" || state == "otherGameLaunchCurrent" || state == "cancel")
                {
                    // Declined: not asked again this session. Cancelled: asked again next time.
                    var again = (Task<bool>)Invoke(w, "OfferUpdateBeforeLaunch", CancellationToken.None);
                    PumpUntil(() => again.IsCompleted, "second offer");
                    Check(state == "cancel" ? !again.Result && asked.Count == 2 : again.Result && asked.Count == 1, state + ": offer repeated wrongly");
                }
                Console.WriteLine("PASS WINDOW launch offers a waiting package update: " + state + " (local cache and fake HTTP only)");
            }
            // A test app that carries two tests leads through them in order, whatever was in use before: the button names the
            // next test, a launch asks before it starts an older one, and nothing is installed unasked.
            foreach (string state in new[] { "olderTest", "publicVersion", "launchAnyway", "lastTest", "wentBack" })
            using (var f = new Fixture(root, publicBetas: state == "publicVersion"))
            {
                var w = f.Window; f.Http.AllowLaunch = true; f.Http.Status["riskAcknowledged"] = true;
                Release first = f.Package("first"), second = f.Package("second"), beta = f.Package("public", "2099-06-01T00:00:00Z");
                first.created = "2099-01-01T00:00:00Z"; second.created = "2099-01-02T00:00:00Z";
                Field<Catalog>(w, "catalog").releases.InsertRange(0, new[] { second, first, beta });
                if (state == "lastTest" || state == "wentBack")
                {
                    var one = f.Store.Install(Path.Combine(f.Store.Cache, first.sha256 + ".zip"), first, CancellationToken.None);
                    f.Store.Install(Path.Combine(f.Store.Cache, second.sha256 + ".zip"), second, CancellationToken.None);
                    if (state == "wentBack") f.Store.Select(one);
                }
                Connect(w); string from = f.Store.Selected.release.id;
                Await(w, "AutoUpdatePackage");
                Check(f.Store.Selected.release.id == from, state + ": a test was installed unasked");
                var button = Button(w, "updatePackage"); string label = Convert.ToString(button.Content);
                var next = state == "lastTest" ? beta : state == "wentBack" ? second : first;
                Check(button.Visibility == Visibility.Visible && label == String.Format(new Strings()["updatePackageTo"], next.DisplayLabel), state + ": the button offers " + label);
                var asked = new List<string>();
                Set(w, "choiceOverride", new Func<string, int>(key => { asked.Add(key); return state == "launchAnyway" ? 0 : 1; }));
                Click(w, Field<Button>(w, "launchButton"));
                bool question = state == "olderTest" || state == "publicVersion" || state == "launchAnyway";
                Check(asked.SequenceEqual(question ? new[] { "launchPackageUpdate" } : new string[0]), state + ": wrong offer " + String.Join(",", asked));
                Check(f.Store.Selected.release.id == (question && state != "launchAnyway" ? first.id : from) && f.Http.Launches == 1 && f.Downloads.Requests == 0,
                    state + ": wrong version launched, or something was downloaded");
                Console.WriteLine("PASS WINDOW a test app leads through its tests: " + state + " (local cache and fake HTTP only)");
            }
            // A launch that changes the version asks which settings to go on with, when there are two sets. Losing the newer
            // ones without a word was the fault (28 Dec 2026): the answer goes to the helper, cancel changes nothing.
            foreach (string state in new[] { "saved", "current", "cancel", "uninstalled", "nothingToAsk", "questionFails", "sameVersion", "olderHelper" })
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowLaunch = true; f.Http.Status["riskAcknowledged"] = true;
                if (state != "olderHelper") f.Http.Status["settingsChoice"] = true;
                f.Http.Status["selected"] = state == "sameVersion" ? f.B.release.buildId : "another-build"; f.Http.Status["selectionMatches"] = state == "sameVersion";
                f.Http.RejectSettingsChoice = state == "questionFails";
                var saved = new { key = "saved", build = f.B.release.buildId, name = "", changedAt = "2026-12-20T10:00:00.0000000+00:00" };
                f.Http.SettingsChoice = state == "nothingToAsk" ? (object)new { ok = true, kind = "", options = new object[0] } :
                    state == "uninstalled" ? new { ok = true, kind = "uninstalled", options = new object[] { saved, new { key = "supplied", build = f.B.release.buildId, name = "", changedAt = "" } } } :
                    new { ok = true, kind = "own", options = new object[] { saved, new { key = "current", build = "gone-build", name = "Gone version", changedAt = "2026-12-28T10:00:00.0000000+00:00" } } };
                Connect(w);
                var asked = new List<string>();
                Set(w, "choiceOverride", new Func<string, int>(key => { asked.Add(key); return state == "cancel" ? -1 : state == "saved" ? 1 : 0; }));
                Click(w, Field<Button>(w, "launchButton"));
                bool question = state == "saved" || state == "current" || state == "cancel" || state == "uninstalled";
                Check(asked.SequenceEqual(question ? new[] { "settingsChoice" } : new string[0]), state + ": wrong settings question " + String.Join(",", asked));
                Check(f.Http.SettingsQuestions == (state == "sameVersion" || state == "olderHelper" ? 0 : 1), state + ": the helper was asked " + f.Http.SettingsQuestions + " times");
                Check(f.Http.Launches == (state == "cancel" ? 0 : 1), state + ": launch count " + f.Http.Launches);
                if (state == "cancel") Check(Field<TextBlock>(w, "operationText").Text == new Strings()["notChanged"] && f.Http.RiskAcknowledgements == 0, "cancelled settings question changed something");
                else Check(Json.Text(Json.Read<Dictionary<string, object>>(f.Http.LaunchBody), "settings") == (state == "uninstalled" ? "supplied" : question ? state : ""), state + ": wrong settings sent: " + f.Http.LaunchBody);
                string shown = Field<string>(w, "settingsQuestion"); var s = new Strings();
                if (state == "saved") Check(shown.StartsWith(String.Format(s["settingsChoice"], f.B.release.DisplayLabel)) && shown.Contains(s["settingsSaved"] + ": from " + f.B.release.DisplayLabel) &&
                    shown.Contains(s["settingsInUse"] + ": from Gone version") && shown.Contains(new DateTimeOffset(2026, 12, 28, 10, 0, 0, TimeSpan.Zero).ToLocalTime().ToString("g", System.Globalization.CultureInfo.GetCultureInfo("en"))),
                    "the question does not say whose settings, or how old: " + shown);
                Console.WriteLine("PASS WINDOW launch asks which settings: " + state + " (fake HTTP only)");
            }
            foreach (string state in new[] { "launchNow", "updateApp" })
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowLaunch = true; f.Http.Status["riskAcknowledged"] = true;
                var app = new LauncherUpdateTests.Adapter();
                var service = new LauncherUpdateService(app); service.CheckAsync(CancellationToken.None).GetAwaiter().GetResult();
                Set(w, "launcherUpdates", service);
                Connect(w);
                Check(Field<TextBlock>(w, "launcherVersion").Text == String.Format(new Strings()["launcherVersion"], "1.0.0") &&
                    Field<Border>(w, "launcherUpdateBar").Visibility == Visibility.Visible, "app update shown twice, or the bar is missing");
                var asked = new List<string>();
                Set(w, "choiceOverride", new Func<string, int>(key => { asked.Add(key); return state == "updateApp" ? 1 : 0; }));
                Click(w, Field<Button>(w, "launchButton"));
                Check(asked.SequenceEqual(new[] { "launchAppUpdate" }), state + ": app update not offered once");
                if (state == "launchNow") Check(f.Http.Launches == 1 && app.Downloads == 0 && app.Applies == 0, "launch now updated the app or did not launch");
                else Check(f.Http.Launches == 0 && app.Downloads == 1, "update and restart launched the game or did not download");
                Console.WriteLine("PASS WINDOW launch offers a waiting app update: " + state + " (fake update adapter and HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w);
                Check(!Field<Expander>(w, "advancedPanel").IsExpanded && !Field<Expander>(w, "recoveryPanel").IsExpanded && !Field<Expander>(w, "recordingOptions").IsExpanded, "expert controls clutter initial public flow");
                var publicTree = Tree((DependencyObject)w.Content).ToArray();
                Check(!publicTree.OfType<TabControl>().Any() && !publicTree.Contains(Field<Expander>(w, "advancedPanel")) &&
                    !publicTree.Contains(Button(w, "web")) && !publicTree.Contains(Button(w, "recordStart")) &&
                    !Field<List<Button>>(w, "actions").Any(b => (string)b.Tag == "install"),
                    "public page retained tabs/recording/developer tools, the version list, or a duplicate install action");
                Check(Field<TextBlock>(w, "packageState").Text.Contains(f.B.release.id), "step02 omitted the actual installed version");
                Click(w, Button(w, "troubleshooting"));
                var helpTree = Tree((DependencyObject)w.Content).ToArray();
                Check(Field<bool>(w, "troubleshootingVisible") && helpTree.Contains(Field<Expander>(w, "controllerPanel")) &&
                    helpTree.Contains(Field<Expander>(w, "advancedPanel")) && helpTree.Contains(Button(w, "web")),
                    "troubleshooting lacks controllers, the version list or developer tools");
                Click(w, Button(w, "backToSetup"));
                Check(!Field<bool>(w, "troubleshootingVisible") && Field<Button>(w, "launchButton").Parent != null,
                    "Back did not restore setup or main action disappeared");
                Click(w, Button(w, "checkUpdates"));
                Check(Field<TextBlock>(w, "catalogState").Text == new Strings()["catalogOffline"] &&
                    Field<Expander>(w, "feedbackPanel").IsExpanded, "failed update refresh was hidden");
                string opened = null; Set(w, "openOverride", new Action<string>(url => opened = url));
                Click(w, Button(w, "web"));
                Check(opened != null && new Uri(opened).AbsoluteUri == "http://127.0.0.1:34671/" && Field<TextBlock>(w, "operationText").Text.Contains("Developer tools opened"), "developer tools did not use connected package's web helper");
                Set(w, "confirmationOverride", new Func<string, bool>(key => false));
                Click(w, Button(w, "reset")); Check(f.Http.Resets == 0, "declining reset still sent it");
                Set(w, "confirmationOverride", new Func<string, bool>(key => true));
                Click(w, Button(w, "reset")); Check(f.Http.Resets == 1, "reset did not reach selected build once");
                Console.WriteLine("PASS WINDOW public setup has one CTA/no tabs; versions and developer tools live in troubleshooting, web uses same package, reset confirms (fake HTTP/browser)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.Status["riskAcknowledged"] = true; f.Http.AllowLaunch = true;
                Connect(w);
                Check(Field<CheckBox>(w, "risk").IsChecked == true && Field<Button>(w, "launchButton").IsEnabled &&
                    ((Release)Field<ComboBox>(w, "releases").SelectedItem).id == f.B.release.id,
                    "returning player lost prior consent or the active build");
                Field<CheckBox>(w, "risk").IsChecked = false; Connect(w);
                Check(Field<CheckBox>(w, "risk").IsChecked == false && !Field<Button>(w, "launchButton").IsEnabled,
                    "reconnect overrode a deliberate consent uncheck");
                Field<CheckBox>(w, "risk").IsChecked = true;
                Click(w, Field<Button>(w, "launchButton"));
                Check(f.Http.Launches == 1, "returning primary did not request launch exactly once");
                Console.WriteLine("PASS WINDOW returning saved consent enables one launch action while deliberate opt-out remains authoritative");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w);
                var choices = Field<ComboBox>(w, "releases"); choices.Items.Add(f.A.release); choices.SelectedItem = f.A.release;
                Check(Convert.ToString(Field<Button>(w, "launchButton").Content) == new Strings()["launch"] &&
                    Field<TextBlock>(w, "packageState").Text.Contains(f.B.release.id) && !Field<TextBlock>(w, "packageState").Text.Contains(f.A.release.id),
                    "browsing the version list changed the main action or the installed package line");
                var asked = new List<string>();
                Set(w, "confirmationOverride", new Func<string, bool>(key => { asked.Add(key); return false; }));
                Click(w, Button(w, "installVersion"));
                Check(f.Store.Selected.release.id == f.B.release.id && asked.SequenceEqual(new[] { "installVersionConfirm" }), "declined version install changed the package");
                Set(w, "confirmationOverride", new Func<string, bool>(key => true));
                Click(w, Button(w, "installVersion"));
                Check(f.Store.Selected.release.id == f.A.release.id && f.Store.State.previous == f.B.folder &&
                    Convert.ToString(Field<Button>(w, "launchButton").Content) == new Strings()["launch"] &&
                    f.Http.Launches == 0 && f.Downloads.Requests == 0, "installing a listed version launched the game, lost rollback or ignored the installed copy");
                Check(!Button(w, "installVersion").IsEnabled, "the version in use can be installed again");
                Check(Button(w, "rollbackPackage").Visibility == Visibility.Visible &&
                    Convert.ToString(Button(w, "rollbackPackage").Content) == String.Format(new Strings()["rollbackTo"], f.B.release.DisplayLabel), "step 02 lost the one-click way back");
                Click(w, Button(w, "rollbackPackage"));
                Check(f.Store.Selected.release.id == f.B.release.id && f.Store.State.previous == f.A.folder && f.Http.Launches == 0, "Back did not return to the previous package");
                Console.WriteLine("PASS WINDOW listed versions install from troubleshooting after a named confirmation; step 02 Back returns in one click");
            }
            using (var f = new Fixture(root))
            {
                // The guide lives on the website only (4 Nov 2026): the footer opens it in the
                // player's language, and the English-only report form says so. No helper is needed.
                // The Controls page (4.0.0) is no copy of it: it is built from the mod's own lists (ControlsTests.cs).
                var w = f.Window; string opened = null; Set(w, "openOverride", new Action<string>(url => opened = url));
                Check(!Field<List<Button>>(w, "actions").Any(b => new[] { "guide", "fullControls" }.Contains(Convert.ToString(b.Tag))),
                    "the launcher still links a guide of its own");
                Click(w, Button(w, "website"));
                Check(opened == "https://chronohaxx.github.io/wuwa-vr/", "the English website link opened " + opened);
                Field<ComboBox>(w, "languages").SelectedIndex = 1; Drain();
                Click(w, Button(w, "website"));
                Check(opened == "https://chronohaxx.github.io/wuwa-vr/l/zh-Hans.html", "the Chinese website link opened " + opened);
                Click(w, Button(w, "report"));
                Check(opened == "https://chronohaxx.github.io/wuwa-vr/feedback.html" && Field<TextBlock>(w, "operationText").Text.Contains("英文"),
                    "the English-only report form did not say so in Chinese: " + opened);
                Check(Field<LauncherBridge>(w, "bridge").Address == null, "opening the website started a helper");
                Console.WriteLine("PASS WINDOW footer opens the website in the player's language; no guide of its own (no helper)");
            }
            using (var f = new Fixture(root))
            {
                Connect(f.Window); f.Http.Status["gameRunning"] = true; f.Http.RejectRecordStart = true; Refresh(f.Window);
                Check(Button(f.Window, "recordStart").IsEnabled && !Button(f.Window, "recordStop").IsEnabled, "recording idle-state gates are wrong");
                Json.Child(f.Http.Status, "recording")["available"] = false; Refresh(f.Window);
                Check(!Button(f.Window, "recordStart").IsEnabled && Field<TextBlock>(f.Window, "recordingState").Text == new Strings()["recordUnavailable"], "unsupported recorder does not explain why Start is disabled");
                Json.Child(f.Http.Status, "recording")["available"] = true; Refresh(f.Window);
                Click(f.Window, Button(f.Window, "recordStart"));
                Check(f.Http.RecordStarts == 1 && Field<TextBox>(f.Window, "details").Text.Contains("Fixture recorder unavailable"), "recording error did not reach actual UI Details");
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "recording" }, { "running", true }, { "message", "Fixture recording" } };
                Json.Child(f.Http.Status, "recording")["running"] = true; Refresh(f.Window);
                Check(!Button(f.Window, "recordStart").IsEnabled && Button(f.Window, "recordStop").IsEnabled, "active recording gates are wrong");
                Check(Field<Button>(f.Window, "cancelButton").Visibility == Visibility.Collapsed, "recording incorrectly offers launch cancellation");
                Click(f.Window, Button(f.Window, "recordStop")); Check(f.Http.RecordStops == 1, "stop recording button used the wrong endpoint");
                Json.Child(f.Http.Status, "recording")["running"] = false;
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "launch" }, { "running", true }, { "message", "Fixture launch waiting" } }; Refresh(f.Window);
                Check(!Button(f.Window, "recordStart").IsEnabled && !Button(f.Window, "recordStop").IsEnabled, "launch allowed conflicting recording actions");
                Check(Field<Button>(f.Window, "cancelButton").IsEnabled && Field<Button>(f.Window, "cancelButton").Visibility == Visibility.Visible, "launch lacks cancellation");
                Click(f.Window, Field<Button>(f.Window, "cancelButton")); Check(f.Http.Cancels == 1, "cancel button did not request cancellation once");
                Console.WriteLine("PASS WINDOW recording error, start/stop gates and launch-only cancellation use actual button events");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowLaunch = true; Connect(w);
                Check(!Field<Button>(w, "launchButton").IsEnabled, "launch bypassed unchecked account risk consent");
                Field<CheckBox>(w, "risk").IsChecked = true;
                // The installed selection, not a recovery-dropdown row, owns launch.
                Field<ComboBox>(w, "installed").SelectedItem = f.A;
                Click(w, Field<Button>(w, "launchButton"));
                Check(f.Http.RiskAcknowledgements == 1 && f.Http.Launches == 1 && Json.Text(Json.Read<Dictionary<string, object>>(f.Http.LaunchBody), "id") == f.B.release.buildId,
                    "launch did not acknowledge risk and request the active installed build exactly once");
                Check(Field<TextBlock>(w, "operationText").Text.Contains("Fixture launch waiting") && Field<ProgressBar>(w, "progress").Visibility == Visibility.Visible,
                    "accepted launch did not show waiting progress");
                Check(!Field<Button>(w, "launchButton").IsEnabled && Field<Button>(w, "cancelButton").IsEnabled && Field<Button>(w, "cancelButton").Visibility == Visibility.Visible,
                    "waiting launch allowed another launch or hid cancellation");
                Click(w, Field<Button>(w, "cancelButton"));
                Check(f.Http.Cancels == 1 && Field<TextBox>(w, "details").Text.Contains("cancelled before the game started") &&
                    Field<TextBlock>(w, "launchState").Text == new Strings()["failCancelled"] &&
                    Field<Button>(w, "launchButton").IsEnabled && Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed,
                    "launch cancellation did not reach a visible terminal state ready for retry");
                Click(w, Field<Button>(w, "launchButton"));
                Check(f.Http.Launches == 2 && f.Http.RiskAcknowledgements == 2, "retry did not send the intended launch once");
                f.Http.Status["gameRunning"] = true; f.Http.Status["injectorRunning"] = true;
                Refresh(w);
                Check(Field<TextBlock>(w, "launchState").Text == new Strings()["awaitingStereo"], "running game was falsely reported as confirmed stereo");
                f.Http.Status["selected"] = f.B.release.buildId; f.Http.Status["selectionMatches"] = true;
                f.Http.Status["processes"] = new[] { new { name = "Custom_UEVR_Injector.exe", pid = 78 } };
                f.Http.Status["launch"] = new Dictionary<string, object> { { "phase", "finished" }, { "firstFrameSeen", true }, { "injectorRunning", true }, { "injectorPid", 78 }, { "buildId", f.B.release.buildId } };
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "launch" }, { "running", false }, { "code", 0 }, { "output", "Fixture launch finished; stereo frame observed" } };
                Refresh(w);
                Check(Field<TextBlock>(w, "launchState").Text == new Strings()["stereoSeen"] && Field<TextBlock>(w, "operationText").Text.Contains("stereo frame observed"),
                    "matching current build/injector evidence did not reach launch status");
                Check(!Field<Button>(w, "launchButton").IsEnabled && Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed && Field<ProgressBar>(w, "progress").Visibility == Visibility.Collapsed,
                    "completed launch retained waiting controls or permitted duplicate launch");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW launch click acknowledges risk, targets active build, waits, cancels, retries and shows matching stereo evidence (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                // The one-screen launch (3 Nov 2026): known phases in plain words with the raw line in
                // Details, a slow start called out, nothing to stop once in VR, and closing then hides
                // at once and stops the helper only after the worker's check.
                var w = f.Window; Connect(w); Field<CheckBox>(w, "risk").IsChecked = true; var s = new Strings();
                var worker = new Dictionary<string, object> { { "current", true }, { "running", true }, { "cancellable", true },
                    { "phase", "injected" }, { "message", "UEVR startup needs attention; still waiting in case it recovers." }, { "ownerPid", 4242 } };
                f.Http.Status["launch"] = worker; f.Http.Status["gameRunning"] = true; Refresh(w);
                Check(Field<TextBlock>(w, "launchState").Text == s["phaseStartingVr"] && Field<TextBlock>(w, "heroTitle").Text == s["heroStarting"] &&
                    Field<TextBlock>(w, "operationText").Text == "" && Field<TextBox>(w, "details").Text.Contains("needs attention") &&
                    Field<StackPanel>(w, "phaseRow").Visibility == Visibility.Visible && Field<Button>(w, "cancelButton").Visibility == Visibility.Visible &&
                    Button(w, "processRecoveryOpen").Visibility == Visibility.Collapsed,
                    "a starting launch showed the raw warning, lost it from Details, hid Stop waiting or offered stuck-process recovery");
                Set(w, "phaseSince", DateTime.UtcNow - TimeSpan.FromMinutes(2)); Invoke(w, "ShowStatus");
                Check(Field<TextBlock>(w, "launchState").Text == s["phaseSlow"], "a slow VR start was not called out");
                worker["phase"] = "settling"; worker["message"] = "Stereo initialization observed; sampling for 30 s."; Refresh(w);
                Check(Field<TextBlock>(w, "heroTitle").Text == s["heroInVr"] && Field<TextBlock>(w, "launchState").Text == s["phaseInVr"] &&
                    Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed && Field<ProgressBar>(w, "progress").Visibility == Visibility.Collapsed &&
                    !Field<Button>(w, "launchButton").IsEnabled, "in VR the launcher still looked busy, offered to stop or allowed a second launch");
                int stops = f.Http.Stops, prompts = 0;
                Set(w, "closeOnlyConfirmOverride", new Func<string, bool>(message => { prompts++; return false; }));
                var close = (Task<bool>)Invoke(w, "PrepareToClose"); Drain();
                Check(!close.IsCompleted && f.Http.Stops == stops, "closing in VR stopped the helper during the worker's check or skipped the wait");
                worker["running"] = false; worker["cancellable"] = false; worker["phase"] = "finished";
                PumpUntil(() => close.IsCompleted, "close after the in-VR check");
                Check(close.GetAwaiter().GetResult() && f.Http.Stops == stops + 1 && prompts == 0, "closing in VR asked, or did not stop the idle helper after the check");
                Console.WriteLine("PASS WINDOW launch phases read plainly, slow start is called out, in-VR needs no stop and closes quietly after the check (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                // Unhappy paths (4 Nov 2026): a failure is marked where it happened (a red "!" on its
                // row, the launch step it stopped at, the hero's outline) with a plain reason, and
                // trying again stays possible. Fake HTTP only.
                var w = f.Window; Connect(w); Field<CheckBox>(w, "risk").IsChecked = true; var s = new Strings();
                var badges = Field<Border[]>(w, "stepBadges"); var numbers = Field<TextBlock[]>(w, "stepNumbers"); var reasons = Field<TextBlock[]>(w, "rowProblems");
                var danger = Field<System.Windows.Media.Brush>(w, "danger"); var chips = Field<TextBlock[]>(w, "phaseChips");
                Func<int, bool> bad = i => numbers[i].Text == "!" && badges[i].Background == danger;
                Func<bool> healthy = () => Enumerable.Range(0, 3).All(i => !bad(i) && reasons[i].Visibility == Visibility.Collapsed) &&
                    Field<Border>(w, "heroCard").BorderBrush == Field<System.Windows.Media.Brush>(w, "line") && Field<Button>(w, "heroHelp").Visibility == Visibility.Collapsed;
                Check(healthy(), "a healthy launcher showed a failure mark");
                // The saved game moved: its row is red, the hero says something needs fixing, Launch waits.
                var game = Json.Child(f.Http.Status, "game"); game["mode"] = "official"; game["launcher"] = @"D:\Moved\launcher.exe"; game["problem"] = "missing"; Refresh(w);
                Check(bad(0) && Field<TextBlock>(w, "gameHint").Text == s["gameSavedMissing"] && Field<TextBlock>(w, "gameHint").Foreground == danger &&
                    Field<TextBlock>(w, "heroTitle").Text == s["heroProblem"] && Field<TextBlock>(w, "launchState").Text == s["problemNext"] &&
                    Field<Border>(w, "heroCard").BorderBrush == Field<System.Windows.Media.Brush>(w, "dangerLine") &&
                    !Field<Button>(w, "launchButton").IsEnabled && Convert.ToString(Field<Button>(w, "launchButton").ToolTip) == s["gameSavedMissing"],
                    "a missing saved game was not marked, or Launch still tried to start it");
                game["mode"] = "manual"; game["launcher"] = ""; game["problem"] = "";
                // No headset runtime: the headset row says why under it.
                Json.Child(f.Http.Status, "openxr")["available"] = false; Refresh(w);
                Check(bad(2) && !bad(0) && reasons[2].Text == s["runtimeUnavailableHint"] && reasons[2].Visibility == Visibility.Visible &&
                    Field<TextBlock>(w, "heroTitle").Text == s["heroProblem"], "an unavailable runtime was not marked on the headset row");
                Json.Child(f.Http.Status, "openxr")["available"] = true;
                // A helper job that failed (a reset) lands under the VR mod row, and the footer line is red.
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "apply" }, { "running", false }, { "error", true }, { "code", 1 }, { "output", "Applying\nFixture profile is locked" } };
                Refresh(w);
                Check(bad(1) && reasons[1].Text == s["failed"] + ": Fixture profile is locked" && Field<TextBlock>(w, "operationText").Foreground == danger,
                    "a failed reset was not marked on the VR mod row: " + reasons[1].Text);
                f.Http.Status["job"] = new Dictionary<string, object> { { "running", false } }; Refresh(w);
                Check(healthy(), "a cleared failure left a red mark");
                // A failed action of the launcher itself goes under its row until the next action.
                Set(w, "gameChoicesOverride", new Func<CancellationToken, Task<GameDiscovery.Result>>(c => { throw new IOException("Fixture drive unreadable"); }));
                Click(w, Button(w, "browse"));
                Check(bad(0) && reasons[0].Text == "Fixture drive unreadable" && Field<TextBlock>(w, "operationText").Foreground == danger, "a failed game search was not marked on the game row");
                Set(w, "gameChoicesOverride", new Func<CancellationToken, Task<GameDiscovery.Result>>(c => Task.FromResult(new GameDiscovery.Result())));
                Click(w, Button(w, "browse")); Click(w, Button(w, "browse"));
                Check(!bad(0), "a later successful action kept the old failure mark");
                // Each way a launch can stop: the step it stopped at, a plain reason, Get help, Launch again.
                foreach (var c in new[] {
                    new { outcome = "ElevationCancelled", phase = "cancelled", reached = "permission-pending", step = 0, key = "failPermissionDeclined", hero = "heroCancelled" },
                    new { outcome = "PreflightFailed", phase = "failed", reached = "preflight", step = 0, key = "failPreflight", hero = "heroFailed" },
                    new { outcome = "ChildExited", phase = "failed", reached = "permission-pending", step = 0, key = "failBlocked", hero = "heroFailed" },
                    new { outcome = "LauncherClosed", phase = "failed", reached = "waiting-for-play", step = 1, key = "failLauncherClosed", hero = "heroFailed" },
                    new { outcome = "TimedOut", phase = "failed", reached = "waiting-for-play", step = 1, key = "failTimedOut", hero = "heroFailed" },
                    new { outcome = "NotInjected", phase = "failed", reached = "game-starting", step = 1, key = "failNoAttach", hero = "heroFailed" },
                    new { outcome = "InjectorExited", phase = "failed", reached = "injected", step = 2, key = "failNoAttach", hero = "heroFailed" },
                    new { outcome = "TargetUnverified", phase = "failed", reached = "injected", step = 2, key = "failLostGame", hero = "heroFailed" },
                    new { outcome = "GameExited", phase = "failed", reached = "settling", step = 3, key = "failGameClosed", hero = "heroFailed" },
                    new { outcome = "Cancelled", phase = "cancelled", reached = "game-starting", step = 1, key = "failCancelled", hero = "heroCancelled" },
                    new { outcome = "Error", phase = "failed", reached = "", step = 0, key = "failUnknown", hero = "heroFailed" } })
                {
                    f.Http.Status["launch"] = new Dictionary<string, object> { { "current", true }, { "running", false }, { "cancellable", false }, { "phase", c.phase },
                        { "outcome", c.outcome }, { "reachedPhase", c.reached }, { "message", "Fixture worker stopped: " + c.outcome } };
                    f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "launch" }, { "running", false }, { "code", 1 }, { "output", "Fixture worker stopped: " + c.outcome } };
                    Refresh(w);
                    bool failed = c.phase == "failed";
                    Check(Field<TextBlock>(w, "heroTitle").Text == s[c.hero] && Field<TextBlock>(w, "launchState").Text == s[c.key] &&
                        Field<StackPanel>(w, "phaseRow").Visibility == Visibility.Visible && chips[c.step].Text == (failed ? "! " : "\u2013 ") + s[new[] { "stepPermission", "stepPlay", "stepStartVr", "stepInVr" }[c.step]] &&
                        Enumerable.Range(0, c.step).All(i => chips[i].Text.StartsWith("\u2713 ")) && Enumerable.Range(c.step + 1, 3 - c.step).All(i => !chips[i].Text.StartsWith("\u2713 ")) &&
                        ((Border)chips[c.step].Parent).Background == (failed ? danger : Field<System.Windows.Media.Brush>(w, "line")) &&
                        (Field<Border>(w, "heroCard").BorderBrush == danger) == failed && (Field<Button>(w, "heroHelp").Visibility == Visibility.Visible) == failed &&
                        (Field<TextBlock>(w, "launchState").Foreground == danger) == failed &&
                        Field<Button>(w, "launchButton").IsEnabled && Field<TextBox>(w, "details").Text.Contains("stopped: " + c.outcome) &&
                        Field<TextBlock>(w, "operationText").Text == "" &&
                        Button(w, "processRecoveryOpen").Visibility == Visibility.Collapsed,
                        c.outcome + " did not show where and why the launch stopped, or blocked trying again: " + Field<TextBlock>(w, "launchState").Text + " / " + chips[c.step].Text);
                }
                Click(w, Field<Button>(w, "heroHelp"));
                Check(Field<bool>(w, "troubleshootingVisible"), "Get help did not open Troubleshooting");
                Invoke(w, "ShowPage", false, false);
                // A launch that stops reporting reads as stuck, not as still starting.
                f.Http.Status["launch"] = new Dictionary<string, object> { { "current", true }, { "running", true }, { "cancellable", true }, { "phase", "injected" },
                    { "stalled", true }, { "ownerPid", 4242 }, { "message", "Fixture worker stopped reporting" } };
                f.Http.Status["job"] = new Dictionary<string, object> { { "running", false } }; Refresh(w);
                Check(Field<TextBlock>(w, "heroTitle").Text == s["heroStalled"] && Field<TextBlock>(w, "launchState").Text == s["failStalled"] &&
                    chips[2].Text.StartsWith("! ") && Field<Border>(w, "heroCard").BorderBrush == danger &&
                    Button(w, "processRecoveryOpen").Visibility == Visibility.Visible, "a stalled launch still read as starting, or hid stuck-process recovery");
                f.Http.Status.Remove("launch");
                // The helper connection lost: the VR mod row is red and points at the recovery card.
                Set(w, "connectionReady", false); Invoke(w, "ShowStatus");
                Check(bad(1) && reasons[1].Text == s["connectionRequired"] && Field<Border>(w, "connectionPanel").Visibility == Visibility.Visible &&
                    Field<TextBlock>(w, "runtime").Text == s["runtimeNotChecked"],
                    "a lost helper connection was not marked on the VR mod row");
                Console.WriteLine("PASS WINDOW unhappy paths: broken rows, every launch outcome, a stall and a lost connection are marked where they happened, with a reason (fake HTTP only)");
            }
            foreach (bool restoreFails in new[] { false, true }) using (var f = new Fixture(root))
            {
                // Prepare uninstall first puts back the UEVR settings from before WuWa VR; if that
                // fails, nothing is removed.
                var w = f.Window; Connect(w); int prepares = 0;
                f.Http.Status["originalBackup"] = true; f.Http.Status["selected"] = f.B.release.buildId; f.Http.RestoreFails = restoreFails;
                Set(w, "uninstallConfirmOverride", new Func<string, bool>(message => true));
                Set(w, "uninstallPrepareOverride", new Func<string, string, CancellationToken, Task<UninstallResult>>((manager, helper, c) => {
                    prepares++; return Task.FromResult(new UninstallResult { RemovedFiles = 1, Message = "Fixture removed", RetainedReasons = new List<string>() });
                }));
                Click(w, Button(w, "prepareUninstall"));
                string result = Field<TextBox>(w, "uninstallResultText").Text;
                Check(f.Http.Restores == 1 && prepares == (restoreFails ? 0 : 1) && result.Contains(new Strings()["uninstallRestoreFailed"]) == restoreFails &&
                    (!restoreFails || result.Contains("close the game before restoring")), "uninstall did not restore the pre-mod settings first, or removed files after it failed");
                Console.WriteLine("PASS WINDOW uninstall restores the pre-mod UEVR settings first; " + (restoreFails ? "a failed restore removes nothing" : "then removes downloads") + " (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); var s = new Strings();
                Check(Field<Border>(w, "consentNotice").Visibility == Visibility.Visible, "the account risk was hidden before it was ever accepted");
                f.Http.Status["riskAcknowledged"] = true; Refresh(w);
                Check(Field<Border>(w, "consentNotice").Visibility == Visibility.Collapsed, "an accepted account risk still fills the main screen");
                Check(Button(w, "playFlat").Visibility == Visibility.Collapsed, "Play without VR offered for a manual game start");
                // Play without VR opens the chosen game launcher itself: never the injector.
                string game = Path.Combine(root, "flat-" + Guid.NewGuid().ToString("N"), "launcher.exe");
                Directory.CreateDirectory(Path.GetDirectoryName(game)); File.WriteAllText(game, "inert fixture, never executed");
                f.Http.Status["game"] = new Dictionary<string, object> { { "saved", true }, { "mode", "launcher" }, { "launcher", game }, { "problem", "" } };
                Set(w, "discovery", new GameDiscovery.Result { Message = "gameSavedFound", Path = game }); Refresh(w);
                string opened = null; Set(w, "openOverride", new Action<string>(target => opened = target));
                Check(Field<TextBlock>(w, "heroTitle").Text == s["heroReady"] && Button(w, "playFlat").Visibility == Visibility.Visible, "a ready setup did not say so or hid Play without VR");
                Click(w, Button(w, "playFlat"));
                Check(opened == game && f.Http.Launches == 0 && Field<TextBlock>(w, "operationText").Text == s["playFlatStarted"], "Play without VR did not open the launcher alone");
                f.Http.Status["gameRunning"] = true; Refresh(w);
                Check(!Button(w, "playFlat").IsEnabled, "Play without VR allowed a second game");
                Console.WriteLine("PASS WINDOW account risk shows until accepted; Play without VR opens only the saved launcher (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                // Save a problem report: one zip, private names out, readable paths kept, no partial file.
                var w = f.Window; Connect(w);
                string reports = Path.Combine(root, "reports-" + Guid.NewGuid().ToString("N")), uevr = Path.Combine(reports, "uevr-profile");
                Directory.CreateDirectory(uevr); File.WriteAllText(Path.Combine(uevr, "config.txt"), "VR_RenderingMethod=0\r\n");
                Set(w, "reportFolderOverride", new Func<string>(() => reports)); Set(w, "settingsFolderOverride", new Func<string>(() => uevr));
                string run = Path.Combine(Field<LauncherBridge>(w, "bridge").Data, "runs", "20261103-120000-fixture"); Directory.CreateDirectory(run);
                string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
                File.WriteAllText(Path.Combine(run, "startup.log"), "Username: " + Environment.UserName + "\r\nProfile " + Path.Combine(home, "AppData") + "\r\nUID: 712345678\r\n");
                string shown = null; Set(w, "openOverride", new Action<string>(target => shown = target));
                Click(w, Button(w, "saveReport"));
                var zip = Directory.GetFiles(reports, "*.zip").Single();
                Check(shown == zip && Directory.GetFiles(reports, "*.partial").Length == 0, "the report was not shown or left a partial file");
                using (var archive = ZipFile.OpenRead(zip))
                {
                    string log; using (var reader = new StreamReader(archive.GetEntry("launches/20261103-120000-fixture/startup.log").Open())) log = reader.ReadToEnd();
                    Check(log.IndexOf(Environment.UserName, StringComparison.OrdinalIgnoreCase) < 0 && log.Contains("%USERPROFILE%") && !log.Contains("712345678"),
                        "the report kept the Windows user name, lost readable paths or kept an account number");
                    Check(archive.GetEntry("report.txt") != null && archive.GetEntry("uevr/config.txt") != null, "the report missed diagnostics or UEVR's settings");
                }
                Console.WriteLine("PASS WINDOW problem report is one redacted zip with diagnostics, launch transcripts and UEVR settings (fixture files only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowLaunch = true; f.Http.RejectLaunch = true; Connect(w);
                Field<CheckBox>(w, "risk").IsChecked = true;
                Click(w, Field<Button>(w, "launchButton"));
                Check(f.Http.Launches == 1 && Field<TextBlock>(w, "operationText").Text.Contains("Fixture Windows permission was declined") &&
                    Field<TextBox>(w, "details").Text.Contains("Fixture Windows permission was declined") && Field<Expander>(w, "feedbackPanel").IsExpanded,
                    "launch HTTP rejection was not visibly explained");
                Check(Field<Button>(w, "launchButton").IsEnabled && Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed,
                    "rejected launch left the screen busy or prevented retry");
                f.Http.RejectLaunch = false;
                Click(w, Field<Button>(w, "launchButton"));
                f.Http.Status["launch"] = new Dictionary<string, object> { { "phase", "failed" } };
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "launch" }, { "running", false }, { "error", true }, { "code", 4 }, { "output", "Fixture Windows permission was cancelled after request" } };
                Refresh(w);
                Check(Field<TextBlock>(w, "operationText").Text.Contains("cancelled after request") && Field<TextBox>(w, "details").Text.Contains("cancelled after request") &&
                    Field<Expander>(w, "feedbackPanel").IsExpanded && Field<Button>(w, "launchButton").IsEnabled && Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed,
                    "asynchronous launch failure hid its error or stranded retry");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW launch request rejection and asynchronous permission failure remain visible and permit retry (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); Field<CheckBox>(w, "risk").IsChecked = true;
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "launch" }, { "running", false }, { "code", 0 }, { "output", "Fixture worker dispatched" } };
                var worker = new Dictionary<string, object> { { "current", true }, { "running", true }, { "cancellable", true },
                    { "phase", "waiting-game" }, { "message", "Fixture Steam is opening; waiting for the selected game" }, { "attemptId", "current-attempt" }, { "ownerPid", 98765 } };
                f.Http.Status["launch"] = worker; Refresh(w);
                Check(Field<TextBlock>(w, "operationText").Text.Contains("Steam is opening") && Field<TextBlock>(w, "launchState").Text.Contains("Steam is opening"), "completed dispatch job hid external worker progress");
                Check(Field<Button>(w, "cancelButton").IsEnabled && Field<Button>(w, "cancelButton").Visibility == Visibility.Visible &&
                    !Field<Button>(w, "launchButton").IsEnabled && !Button(w, "useSimulator").IsEnabled && Field<ProgressBar>(w, "progress").IsIndeterminate,
                    "pending worker hid Stop waiting or allowed a conflicting launch/runtime action");
                var blockedClose = (Task<bool>)Invoke(w, "PrepareToClose"); PumpUntil(() => blockedClose.IsCompleted, "pending worker close guard");
                Check(!blockedClose.GetAwaiter().GetResult() && f.Http.Stops == 0 && Field<TextBox>(w, "details").Text.Contains("98765") &&
                    Field<TextBlock>(w, "operationText").Text.Contains(new Strings()["closeStartup"]), "closing abandoned the pending worker or hid its process identity");
                Click(w, Field<Button>(w, "cancelButton"));
                Check(f.Http.Cancels == 1 && Field<TextBox>(w, "details").Text.Contains("cancelled before the game started") &&
                    Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed && Field<Button>(w, "launchButton").IsEnabled, "external worker Stop waiting failed");
                // The same completed job can outlive a worker failure: only phase/message change.
                worker["running"] = false; worker["cancellable"] = false; worker["phase"] = "failed"; worker["message"] = "Fixture Steam handoff failed after dispatch";
                f.Http.Status["launch"] = worker; Refresh(w);
                Check(Field<TextBlock>(w, "launchState").Text == new Strings()["failUnknown"] && Field<TextBox>(w, "details").Text.Contains("handoff failed after dispatch") &&
                    Field<Expander>(w, "feedbackPanel").IsExpanded && Field<Expander>(w, "feedbackPanel").Visibility == Visibility.Visible,
                    "terminal external worker failure stayed hidden behind successful dispatch");
                worker["current"] = false; worker["running"] = true; worker["cancellable"] = true; worker["message"] = "Stale worker must not block"; Refresh(w);
                Check(Field<Button>(w, "launchButton").IsEnabled && Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed &&
                    !Field<TextBlock>(w, "operationText").Text.Contains("Stale worker"), "historical worker affected current controls");
                f.Http.Status["gameRunning"] = true; f.Http.Status["injectorRunning"] = true; Refresh(w);
                var idleClose = (Task<bool>)Invoke(w, "PrepareToClose"); PumpUntil(() => idleClose.IsCompleted, "idle helper close");
                Check(idleClose.GetAwaiter().GetResult() && f.Http.Stops == 1 && Json.Flag(f.Http.Status, "gameRunning") && Json.Flag(f.Http.Status, "injectorRunning") && f.Http.Launches == 0,
                    "idle launcher exit failed to stop its helper exactly once or changed the running game");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW external worker remains visible/cancellable after dispatch, late failure expands, stale worker is ignored (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w);
                f.Http.Status["launch"] = new Dictionary<string, object> {
                    { "phase", "preflight" }, { "message", "Launching 3.7 + reflection + far lighting fix v2 · 1 Oct 18:17 BST" },
                    { "buildId", "lightfix2-20261001" }, { "started", "2026-10-04T15:54:54.8465528+01:00" },
                    { "current", true }, { "running", true }, { "cancellable", true }, { "runId", "20261004-155455" } };
                Refresh(w); Check(Field<bool>(w, "unresolvedStartup"), "reported Oct4 receipt fixture did not reproduce sticky close state");
                // The worker can exit after the last poll. Close must consult the
                // corrected backend state, not reject from the old UI snapshot.
                Json.Child(f.Http.Status, "launch")["current"] = false;
                Json.Child(f.Http.Status, "launch")["running"] = false;
                Json.Child(f.Http.Status, "launch")["ownerCheck"] = "exited";
                int reads = f.Http.StatusReads, prompts = 0;
                Set(w, "closeOnlyConfirmOverride", new Func<string, bool>(message => { prompts++; return false; }));
                var close = (Task<bool>)Invoke(w, "PrepareToClose"); PumpUntil(() => close.IsCompleted, "stale receipt close refresh");
                Check(close.GetAwaiter().GetResult() && f.Http.StatusReads > reads && f.Http.Stops == 1 && prompts == 0 && !Field<bool>(w, "unresolvedStartup"),
                    "stale Oct4 launch receipt trapped Close or skipped safe verified idle-helper shutdown");
                Console.WriteLine("PASS WINDOW reported Oct4 launch state is rechecked on Close; exited worker permits verified helper shutdown without confirmation (fake HTTP only)");
            }
            foreach (bool stall in new[] { false, true }) using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); f.Http.KeepCancelRunning = true;
                f.Http.CompleteCancelAfterReads = stall ? 0 : 3; f.Http.StallCancelStatus = stall;
                Set(w, "cancelGrace", TimeSpan.FromMilliseconds(stall ? 150 : 1200));
                f.Http.Status["launch"] = new Dictionary<string, object> { { "current", true }, { "running", true },
                    { "cancellable", true }, { "phase", "injected" }, { "ownerPid", 98765 }, { "message", "Fixture startup waiting" } };
                Refresh(w); var watch = System.Diagnostics.Stopwatch.StartNew();
                Click(w, Field<Button>(w, "cancelButton"));
                Check(f.Http.Cancels == 1 && f.Http.Stops == 0 && f.Http.Launches == 0 && watch.Elapsed.TotalSeconds < 3,
                    "cancellation grace was unbounded or performed another process operation");
                if (stall) {
                    Check(Field<bool>(w, "troubleshootingVisible") && Field<Expander>(w, "processRecoveryPanel").IsExpanded &&
                        Field<bool>(w, "unresolvedStartup"), "status deadline hid unresolved cancellation or trapped the window");
                    f.Http.StallCancelStatus = false;
                } else {
                    Check(f.Http.CancelStatusReads == 3 && !Field<bool>(w, "troubleshootingVisible") &&
                        !Field<bool>(w, "unresolvedStartup") && !Field<Expander>(w, "processRecoveryPanel").IsExpanded,
                        "normal delayed cancellation incorrectly opened stuck-process recovery");
                }
                Console.WriteLine("PASS WINDOW cancellation grace " + (stall ? "bounds a hung status request and exposes recovery" : "allows normal worker polling without premature recovery") + " (fake HTTP only)");
            }
            foreach (bool refuseCancel in new[] { false, true }) using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); f.Http.KeepCancelRunning = true; f.Http.RejectCancel = refuseCancel;
                Set(w, "cancelGrace", TimeSpan.FromMilliseconds(100));
                f.Http.Status["launch"] = new Dictionary<string, object> {
                    { "phase", "preflight" }, { "message", "Previous startup stopped reporting. Review stuck launcher processes." },
                    { "buildId", "lightfix2-20261001" }, { "started", "2026-10-04T15:54:54.8465528+01:00" },
                    { "current", true }, { "running", true }, { "cancellable", true }, { "ownerPid", 98765 }, { "stalled", true }, { "ownerVerified", true } };
                Refresh(w);
                Check(Field<ProgressBar>(w, "progress").Visibility == Visibility.Collapsed && !Field<ProgressBar>(w, "progress").IsIndeterminate &&
                    Button(w, "processRecoveryOpen").Visibility == Visibility.Visible && Button(w, "processRecoveryOpen").IsEnabled &&
                    !Button(w, "repair").IsEnabled && !Button(w, "useSimulator").IsEnabled, "stalled worker looked healthy or allowed conflicting repair/runtime writes");
                Click(w, Field<Button>(w, "cancelButton"));
                Check(f.Http.Cancels == 1 && f.Http.Stops == 0 && Field<bool>(w, "troubleshootingVisible") && Field<Expander>(w, "processRecoveryPanel").IsExpanded &&
                    Button(w, "processRecoveryScan").IsEnabled && Field<RecoveryReport>(w, "processRecoveryReport") == null &&
                    Field<TextBox>(w, "details").Text.Contains(refuseCancel ? "owner cannot be verified" : new Strings()["cancelPending"]),
                    "unacknowledged/refused cancellation hid recovery, claimed stop, scanned automatically or killed a helper");
                string prompt = null; int prompts = 0;
                Set(w, "closeOnlyConfirmOverride", new Func<string, bool>(message => { prompt = message; prompts++; return false; }));
                var stay = (Task<bool>)Invoke(w, "PrepareToClose"); PumpUntil(() => stay.IsCompleted, "declined launcher-only close");
                Check(!stay.GetAwaiter().GetResult() && prompts == 1 && prompt.Contains("98765") && prompt.Contains("keep running") && f.Http.Stops == 0,
                    "declined close did not preserve worker/identity or disclose background activity");
                Set(w, "closeOnlyConfirmOverride", new Func<string, bool>(message => true));
                var leave = (Task<bool>)Invoke(w, "PrepareToClose"); PumpUntil(() => leave.IsCompleted, "confirmed launcher-only close");
                Check(leave.GetAwaiter().GetResult() && f.Http.Stops == 0 && f.Http.Launches == 0 && f.Http.RuntimeChanges == 0 &&
                    Json.Flag(Json.Child(f.Http.Status, "launch"), "running"), "explicit window-only exit stopped/mutated the background worker or trapped the user");
                Console.WriteLine("PASS WINDOW stalled worker/refused cancellation exposes recovery; explicit launcher-only close discloses and preserves background activity (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w);
                f.Http.Status["launch"] = new Dictionary<string, object> { { "current", true }, { "running", false }, { "cancellable", false },
                    { "activityUnknown", true }, { "ownerCheck", "inaccessible" }, { "message", "Cannot check the previous startup owner. Review stuck launcher processes." } };
                Refresh(w);
                Check(!Button(w, "repair").IsEnabled && !Button(w, "useSimulator").IsEnabled && !Field<Button>(w, "launchButton").IsEnabled &&
                    Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed && Field<ProgressBar>(w, "progress").Visibility == Visibility.Collapsed &&
                    Button(w, "processRecoveryOpen").IsEnabled && Button(w, "processRecoveryOpen").Visibility == Visibility.Visible,
                    "inaccessible owner was mistaken for idle or offered an unsafe/unusable cancel");
                Click(w, Button(w, "processRecoveryOpen"));
                Check(Field<Expander>(w, "processRecoveryPanel").IsExpanded && Button(w, "processRecoveryScan").IsEnabled && f.Http.Stops == 0,
                    "inaccessible owner blocked independent recovery or automatically stopped a helper");
                Set(w, "closeOnlyConfirmOverride", new Func<string, bool>(message => true));
                var close = (Task<bool>)Invoke(w, "PrepareToClose"); PumpUntil(() => close.IsCompleted, "unknown owner explicit close");
                Check(close.GetAwaiter().GetResult() && f.Http.Stops == 0, "unknown owner could not be left untouched through explicit window-only close");
                Console.WriteLine("PASS WINDOW inaccessible owner remains protected without misleading spinner or cancel; independent recovery and explicit window-only exit remain available");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); f.Http.StallStatus = true;
                Set(w, "closeTimeout", TimeSpan.FromMilliseconds(40)); string prompt = null;
                Set(w, "closeOnlyConfirmOverride", new Func<string, bool>(message => { prompt = message; return true; }));
                var elapsed = Stopwatch.StartNew(); var close = (Task<bool>)Invoke(w, "PrepareToClose");
                PumpUntil(() => close.IsCompleted, "unresponsive helper close deadline");
                Check(close.GetAwaiter().GetResult() && elapsed.Elapsed < TimeSpan.FromSeconds(2) && f.Http.Stops == 0 &&
                    prompt.Contains(new Strings()["closeCheckTimeout"]) && Field<Expander>(w, "processRecoveryPanel").IsExpanded,
                    "unresponsive helper trapped Close, retried outside the deadline or hid window-only exit");
                Console.WriteLine("PASS WINDOW helper status hang reaches bounded explicit launcher-only close without killing anything (inert cancelled request)");
            }
            foreach (bool cooperate in new[] { true, false }) using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); int prompts = 0;
                Set(w, "closeTimeout", TimeSpan.FromMilliseconds(60));
                Set(w, "closeOnlyConfirmOverride", new Func<string, bool>(message => { prompts++; return true; }));
                var heldWrite = new TaskCompletionSource<bool>();
                var local = (Task)Invoke(w, "Run", new Func<CancellationToken, Task>(c => cooperate ? Task.Delay(Timeout.Infinite, c) : heldWrite.Task));
                Check(Field<CancellationTokenSource>(w, "operation") != null, "inert local operation did not start");
                var close = (Task<bool>)Invoke(w, "PrepareToClose"); PumpUntil(() => close.IsCompleted, "cancel local operation before close");
                Check(close.GetAwaiter().GetResult() == cooperate && prompts == 0 && f.Http.Stops == (cooperate ? 1 : 0),
                    "close failed to cancel a request cooperatively or allowed unsafe exit in a held package-write boundary");
                heldWrite.TrySetResult(true); PumpUntil(() => local.IsCompleted, "inert local operation safe boundary");
                local.GetAwaiter().GetResult();
                Console.WriteLine("PASS WINDOW Close cancels local requests but preserves unfinished package-write boundary (inert tasks only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.AllowRecordStart = true; Connect(w);
                f.Http.Status["gameRunning"] = true; Refresh(w);
                Field<ComboBox>(w, "source").SelectedIndex = 1; Field<ComboBox>(w, "fps").SelectedIndex = 2;
                Field<ComboBox>(w, "size").SelectedIndex = 2; Field<ComboBox>(w, "purpose").SelectedIndex = 0;
                // 1.2.6: the launcher's microphones fill the choice by name; Off stays chosen until one is picked.
                const string beyond = "{0.0.1.00000000}.{75b22807-fd1e-4d5f-b0de-9166b18ff01d}";
                Json.Child(f.Http.Status, "recording")["microphones"] = new object[] {
                    new Dictionary<string, object> { { "id", beyond }, { "name", "Microphone (Beyond)" }, { "default", true } },
                    new Dictionary<string, object> { { "id", "--sound" }, { "name", "not an ID the launcher sends" } } };
                Refresh(w);
                var mic = Field<ComboBox>(w, "recordMic");
                Check(mic.Items.Count == 3 && (string)mic.Items[2] == "Microphone (Beyond)" && mic.SelectedIndex == 0 && !Field<ComboBox>(w, "recordMicVolume").IsEnabled,
                    "microphone list did not reach the choice, kept a malformed ID, or a microphone was chosen unasked");
                mic.SelectedIndex = 2; Field<ComboBox>(w, "recordMicVolume").SelectedIndex = 3;
                Click(w, Button(w, "recordStart"));
                var body = Json.Read<Dictionary<string, object>>(f.Http.RecordingBody);
                Check(f.Http.RecordStarts == 1 && Json.Flag(body, "videoOnly") && Json.Text(body, "source") == "steamvr" && Json.Text(body, "fps") == "60" && Json.Text(body, "eyeWidth") == "1280" &&
                    Json.Flag(body, "sound"), "recording controls sent different capture options (sound is on by default)");
                Check(Json.Text(body, "microphone") == beyond && Json.Text(body, "micVolume") == "150", "the chosen microphone or its volume was not sent");
                Check(Json.Flag(body, "soundFiles"), "separate sound files are not on by default");
                // Unplugged while chosen: it stays chosen, shown as not connected.
                Json.Child(f.Http.Status, "recording")["microphones"] = new object[0]; Refresh(w);
                Check(mic.Items.Count == 3 && (string)mic.Items[2] == new Strings()["micMissing"] && mic.SelectedIndex == 2, "an unplugged microphone lost the choice");
                Check(Field<TextBlock>(w, "recordingState").Text == new Strings()["recordingActive"] && !Button(w, "recordStart").IsEnabled && Button(w, "recordStop").IsEnabled,
                    "recording start did not expose its active state and stop action");
                Check(Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed && !Field<ComboBox>(w, "source").IsEnabled, "recording offered launch cancellation or mutable capture options");
                Click(w, Button(w, "recordStop"));
                Check(f.Http.RecordStops == 1 && Json.Flag(Json.Child(f.Http.Status, "recording"), "stopping"), "stop did not request recorder finalization");
                Json.Child(f.Http.Status, "recording")["running"] = false; Json.Child(f.Http.Status, "recording")["stopping"] = false;
                f.Http.Status["job"] = new Dictionary<string, object> { { "kind", "recording" }, { "running", false }, { "code", 0 }, { "output", "Fixture recording saved successfully" } };
                Refresh(w);
                Check(f.Http.RecordStops == 1 && Field<TextBlock>(w, "recordingState").Text == new Strings()["recordReady"] &&
                    Button(w, "recordStart").IsEnabled && !Button(w, "recordStop").IsEnabled && Field<ComboBox>(w, "source").IsEnabled,
                    "recording stop did not return controls to ready state");
                Check(Field<TextBlock>(w, "operationText").Text.Contains("Fixture recording saved successfully") &&
                    Field<ProgressBar>(w, "progress").Visibility == Visibility.Collapsed && f.Http.Writes.All(path => new[] { "/api/language", "/api/record-start", "/api/record-stop" }.Contains(path)),
                    "successful recording output was hidden or another action was requested");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW recording click sends selected options, becomes active, stops and returns to ready with its saved result (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; var bridge = Field<LauncherBridge>(w, "bridge");
                f.Http.IdentityRoot = Path.Combine(f.Store.Root, "old-package", "app"); f.Http.IdentityPid = int.MaxValue;
                Json.Save(Path.Combine(bridge.Data, "launcher.json"), new { url = "http://127.0.0.1:34671/", pid = f.Http.IdentityPid, app = f.Http.IdentityRoot });
                Click(w, Button(w, "retryConnection"));
                var conflict = bridge.Conflict;
                Check(conflict != null && Field<Border>(w, "connectionPanel").Visibility == Visibility.Visible && !Field<Button>(w, "launchButton").IsEnabled,
                    "actual retry event did not show the conflicting-helper recovery state");
                string evidence = Field<TextBox>(w, "details").Text;
                foreach (int language in new[] { 1, 0 })
                {
                    Field<ComboBox>(w, "languages").SelectedIndex = language; Drain();
                    var translations = new Strings { Language = language == 1 ? "zh-Hans" : "en" };
                    Check(bridge.Conflict == conflict && bridge.Address == null && Field<Border>(w, "connectionPanel").Visibility == Visibility.Visible &&
                        Field<TextBlock>(w, "connectionMessage").Text.StartsWith(translations["launcherConflict"], StringComparison.Ordinal) &&
                        Field<TextBlock>(w, "connectionMessage").Text.Contains(conflict.AppRoot), "language change lost or failed to translate the conflict");
                    Check(Button(w, "openExisting").IsEnabled && Button(w, "switchLauncher").IsEnabled && Button(w, "retryConnection").IsEnabled &&
                        Convert.ToString(Button(w, "switchLauncher").Content) == translations["switchLauncher"] && !Field<Button>(w, "launchButton").IsEnabled &&
                        Field<TextBox>(w, "details").Text == evidence, "language rebuild lost recovery actions, guards or error evidence");
                    Offscreen(w);
                }
                Check(f.Http.Writes.Count == 0, "conflict/language flow wrote to the wrong helper");
                Console.WriteLine("PASS WINDOW conflict from an actual retry click survives EN/zh language events with recovery actions and error evidence intact");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; f.Http.OfflineFolder = f.B.folder;
                File.Delete(Path.Combine(f.Store.Folder(f.B), "python/pythonw.exe"));
                Click(w, Button(w, "retryConnection"));
                Check(!Field<bool>(w, "connectionReady") && Field<Border>(w, "connectionPanel").Visibility == Visibility.Visible,
                    "missing active helper did not expose recovery");
                foreach (string key in new[] { "repair", "useVersion", "rollback" }) Check(Button(w, key).IsEnabled, "broken active package disabled " + key);
                Click(w, Button(w, "repair"));
                Check(f.Store.Selected.release.id == f.B.release.id && f.Store.Selected.folder != f.B.folder && Field<bool>(w, "connectionReady"),
                    "repair could not replace a broken active package without starting it");
                PackageStore.Verify(f.Store.Folder(f.Store.Selected), f.B.release, CancellationToken.None);
                Check(f.Http.Stops == 0 && f.Downloads.Requests == 0 && f.Http.Launches == 0, "broken package recovery touched a process, download or game");
                Console.WriteLine("PASS WINDOW missing active helper stays repairable and is rebuilt from verified cache without executing the broken package");
            }
            foreach (string selectionAction in new[] { "useVersion", "rollback" }) using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); Field<CheckBox>(w, "risk").IsChecked = true;
                Field<ComboBox>(w, "installed").SelectedItem = f.A;
                // Fails inside the fake HTTP token check, before any process-start fallback.
                f.Http.RejectedTokenFolder = f.A.folder;
                Click(w, Button(w, selectionAction));
                Check(f.Store.Selected.folder == f.A.folder && !Field<bool>(w, "connectionReady") &&
                    ((Release)Field<ComboBox>(w, "releases").SelectedItem).id == f.A.release.id &&
                    Convert.ToString(Field<Button>(w, "launchButton").Content) == new Strings()["launch"],
                    selectionAction + " committed selection but retained an obsolete install target after connection failure");
                f.Http.RejectedTokenFolder = null;
                Click(w, Button(w, "retryConnection"));
                Check(Field<bool>(w, "connectionReady") && Field<Button>(w, "launchButton").IsEnabled &&
                    Convert.ToString(Field<Button>(w, "launchButton").Content) == new Strings()["launch"] &&
                    ((Release)Field<ComboBox>(w, "releases").SelectedItem).id == f.A.release.id &&
                    f.Store.Selected.folder == f.A.folder && f.Http.Launches == 0 && f.Downloads.Requests == 0,
                    selectionAction + " retry did not preserve the committed version and return to Launch");
                Console.WriteLine("PASS WINDOW " + selectionAction + " connection failure/retry retains selected package and correct Launch action (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); string copied = null;
                Set(w, "diagnosticsCopyOverride", new Action<string>(value => copied = value));
                Set(w, "lastNativeError", "IOException: Fixture native failure\n" + @"C:\Users\private-person\Native Log\failure.txt" +
                    "\nUserName: private-person\ntoken=native-secret\nAccount " + Environment.UserName);
                Field<TextBox>(w, "details").Text = "Fixture detail status\n" + @"\\private-server\share\private-person\detail.log" +
                    "\nserial: device-secret\n" + @"HID\VID_1234&PID_5678\unique-device";
                f.Http.DiagnosticsReply = "Selected build: window-b\nOpenXR: SteamVR\n" +
                    @"file:///C:/Users/private-person/backend.log" + "\nAuthorization: Bearer backend-secret\n" +
                    @"%USERPROFILE%\Private Folder\log.txt" + "\napi_key=service-secret";
                Click(w, Button(w, "copyDiagnostics"));
                Check(copied.Contains("IOException: Fixture native failure") && copied.Contains("Fixture detail status") &&
                    copied.Contains("Selected build: window-b") && copied.Contains("OpenXR: SteamVR") && copied.Contains("[path]") && copied.Contains("[device]"),
                    "diagnostic redaction lost useful native/backend status or skipped a source");
                foreach (var secret in new[] { "private-person", "private-server", "native-secret", "device-secret", "unique-device", "backend-secret", "service-secret", @"C:\Users", "%USERPROFILE%", "Account " + Environment.UserName })
                    Check(!copied.Contains(secret), "assembled diagnostics leaked " + secret);
                f.Http.DiagnosticsFailure = "password=exception-secret\n" + @"C:\Users\private-person\unavailable.log";
                Click(w, Button(w, "copyDiagnostics"));
                Check(copied.Contains(new Strings()["backendUnavailable"]) && !copied.Contains("exception-secret") &&
                    !copied.Contains("private-person") && Field<TextBlock>(w, "operationText").Text == new Strings()["diagnosticsLocalOnly"],
                    "backend diagnostic failure bypassed redaction or claimed a complete report");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW general copied diagnostics redact native details/backend/errors while preserving useful status (fake HTTP/clipboard)");
            }
            foreach (bool wrongBuild in new[] { false, true }) using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w);
                var release = Json.Read<Release>(Json.Write(f.A.release));
                // The archive really is intact: only the selected release identity
                // differs. Keep its exact bytes, size and checksum in the cache.
                if (wrongBuild) release.buildId += "-wrong"; else release.id += "-wrong";
                release.Validate();
                var choices = Field<ComboBox>(w, "releases"); choices.Items.Add(release); choices.SelectedItem = release;
                Set(w, "confirmationOverride", new Func<string, bool>(key => key == "installVersionConfirm"));
                var bridge = Field<LauncherBridge>(w, "bridge"); var address = bridge.Address;
                string priorState = Json.Write(f.Store.State);
                string priorDiskState = File.ReadAllText(Path.Combine(f.Store.Root, "manager.json"));
                int priorWrites = f.Http.Writes.Count;
                Click(w, Button(w, "installVersion"));
                Check(Field<TextBox>(w, "details").Text.Contains("Package identity does not match selected release") &&
                    Field<Expander>(w, "feedbackPanel").IsExpanded, "mismatched intact archive did not show its identity rejection");
                Check(f.Http.Stops == 0 && !f.Http.Writes.Skip(priorWrites).Any() && f.Http.Launches == 0 && f.Downloads.Requests == 0,
                    "identity rejection stopped the working helper, wrote to it, launched or downloaded");
                Check(f.Store.Selected.folder == f.B.folder && Tests.CanonicalJson(Json.Write(f.Store.State)) == Tests.CanonicalJson(priorState) &&
                    File.ReadAllText(Path.Combine(f.Store.Root, "manager.json")) == priorDiskState,
                    "identity rejection changed the selected package, rollback state or persisted settings");
                Check(Field<bool>(w, "connectionReady") && bridge.Address == address && address != null,
                    "identity rejection disconnected the existing helper");
                // Returning to the retained package must need no repair/reconnect.
                choices.SelectedItem = f.B.release;
                Check(Field<Button>(w, "launchButton").IsEnabled &&
                    Convert.ToString(Field<Button>(w, "launchButton").Content) == new Strings()["launch"],
                    "identity rejection stranded the existing package instead of retaining Launch");
                Console.WriteLine("PASS WINDOW intact cached archive with wrong " + (wrongBuild ? "build" : "release") +
                    " identity is rejected before helper stop and retains selected package/connection (fake HTTP only)");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window; Connect(w); Field<CheckBox>(w, "risk").IsChecked = true;
                // Reproduce an actual install promotion failure after the helper has stopped.
                var failingStore = (PackageStore)Activator.CreateInstance(typeof(PackageStore), BindingFlags.NonPublic | BindingFlags.Instance, null,
                    new object[] { f.Store.Root, new Action<string, string>((from, to) => { throw new IOException("Fixture permanent promotion failure"); }) }, null);
                Set(w, "store", failingStore);
                Click(w, Button(w, "repair"));
                Check(f.Http.Stops == 1 && !Field<bool>(w, "connectionReady") && Field<LauncherBridge>(w, "bridge").Address == null,
                    "failed package promotion left a falsely connected state");
                Check(Field<Border>(w, "connectionPanel").Visibility == Visibility.Visible && Button(w, "retryConnection").IsEnabled &&
                    !Field<Button>(w, "launchButton").IsEnabled && !Button(w, "useSimulator").IsEnabled,
                    "failed installation hid retry or left live actions enabled");
                Check(failingStore.Selected.folder == f.B.folder && Field<TextBox>(w, "details").Text.Contains("Fixture permanent promotion failure"),
                    "failed promotion changed active selection or lost error evidence");
                Click(w, Button(w, "retryConnection"));
                Check(Field<bool>(w, "connectionReady") && Field<Button>(w, "launchButton").IsEnabled && String.IsNullOrWhiteSpace(Field<TextBox>(w, "details").Text),
                    "retry could not reconnect the preserved active package cleanly");
                Console.WriteLine("PASS WINDOW failed promotion clears stale readiness, preserves installed selection and provides a working Retry");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window;
                var work = (Task)Invoke(w, "Run", new Func<CancellationToken, Task>(c => Task.Delay(Timeout.Infinite, c)));
                Click(w, Field<Button>(w, "cancelButton"));
                work.GetAwaiter().GetResult();
                Check(!Field<bool>(w, "connectionReady") && Field<Border>(w, "connectionPanel").Visibility == Visibility.Visible && Button(w, "retryConnection").IsEnabled,
                    "cancelling before the first connection hid Retry");
                Click(w, Button(w, "retryConnection"));
                Check(Field<bool>(w, "connectionReady") && f.Http.Stops == 0 && f.Http.Launches == 0, "cancel/retry could not recover without game side effects");
                Console.WriteLine("PASS WINDOW cancellation before first connection leaves a visible working Retry");
            }
            using (var f = new Fixture(root))
            {
                var w = f.Window;
                var work = (Task)Invoke(w, "Run", new Func<CancellationToken, Task>(c => { throw new TaskCanceledException("Fixture transport timeout, not user cancellation"); }));
                PumpUntil(() => work.IsCompleted, "transport timeout feedback"); work.GetAwaiter().GetResult();
                Check(Field<TextBlock>(w, "operationText").Text.Contains(new Strings()["failed"]) &&
                    Field<TextBox>(w, "details").Text == new Strings()["requestInterrupted"] && Field<Expander>(w, "feedbackPanel").IsExpanded,
                    "transport timeout was mislabeled as user Cancelled or hidden");
                Check(Field<Button>(w, "cancelButton").Visibility == Visibility.Collapsed && Field<ProgressBar>(w, "progress").Visibility == Visibility.Collapsed,
                    "transport timeout left an endless spinner");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW transport cancellation is actionable failure; explicit user cancellation remains separate");
            }
            using (var f = new Fixture(root, false))
            {
                var w = f.Window; var pending = new TaskCompletionSource<ControllerDiagnostics.Report>(); int reads = 0;
                Set(w, "controllerProbeOverride", new Func<CancellationToken, Task<ControllerDiagnostics.Report>>(c => { Interlocked.Increment(ref reads); return pending.Task; }));
                Invoke(w, "ShowPage", true, false); Field<Expander>(w, "controllerPanel").IsExpanded = true;
                Check(!Button(w, "controllerCopy").IsEnabled && Button(w, "controllerRefresh").IsEnabled, "controller check requires an installed helper or exposes empty copy");
                Button(w, "controllerRefresh").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                Check(Field<bool>(w, "controllerChecking") && Field<TextBlock>(w, "controllerState").Text == new Strings()["controllerChecking"] &&
                    !Button(w, "controllerRefresh").IsEnabled && !Button(w, "controllerCopy").IsEnabled, "controller check lacks its local pending state");
                Check(Field<CancellationTokenSource>(w, "operation") == null && Field<ComboBox>(w, "languages").IsEnabled && Button(w, "browse").IsEnabled,
                    "controller probe blocked the normal launcher flow");
                pending.SetResult(ControllerSnapshot()); PumpUntil(() => !Field<bool>(w, "controllerChecking"), "controller snapshot");
                Check(reads == 1 && Field<TextBox>(w, "controllerDetails").Text.Contains("Slot 0: connected") &&
                    Field<TextBox>(w, "controllerDetails").Text.Contains("Slot 3: not connected") && Button(w, "controllerCopy").IsEnabled,
                    "controller snapshot omitted Windows slot results");
                Field<ComboBox>(w, "languages").SelectedIndex = 1; Drain();
                Check(Field<Expander>(w, "controllerPanel").IsExpanded && Field<TextBox>(w, "controllerDetails").Text.Contains("槽位 0：已连接") && reads == 1,
                    "language rebuild lost or re-ran controller results");
                string copied = null; Set(w, "controllerCopyOverride", new Action<string>(value => copied = value));
                Click(w, Button(w, "controllerCopy"));
                Check(copied != null && copied.Contains("Reality Runner") && copied.Contains("槽位 3") && !copied.Contains("private-person") &&
                    !copied.Contains("secret-serial") && !copied.Contains(@"C:\") && f.Http.Writes.Count == 0 && f.Http.Launches == 0,
                    "controller report leaked identifiers, used a helper or changed the game");
                Offscreen(w);
                Console.WriteLine("PASS WINDOW controller snapshot works without helper, stays nonblocking, survives EN/zh and copies only redacted labels (fake probe/clipboard)");
            }
            using (var f = new Fixture(root, false))
            {
                var w = f.Window; var late = new TaskCompletionSource<ControllerDiagnostics.Report>();
                Set(w, "controllerTimeout", TimeSpan.FromMilliseconds(20));
                Set(w, "controllerProbeOverride", new Func<CancellationToken, Task<ControllerDiagnostics.Report>>(c => late.Task));
                Button(w, "controllerRefresh").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                PumpUntil(() => !Field<bool>(w, "controllerChecking"), "controller timeout");
                Check(Field<TextBlock>(w, "controllerState").Text == new Strings()["controllerTimedOut"] &&
                    Button(w, "controllerRefresh").IsEnabled && Button(w, "controllerCopy").IsEnabled, "timeout stranded controller retry/report");
                string timeoutReport = null; Set(w, "controllerCopyOverride", new Action<string>(value => timeoutReport = value));
                Click(w, Button(w, "controllerCopy"));
                Check(timeoutReport.Contains(new Strings()["controllerTimedOut"]), "timeout report was unavailable");
                var fresh = ControllerSnapshot(); fresh.XInputStatus = "partial";
                Set(w, "controllerTimeout", TimeSpan.FromSeconds(10));
                Set(w, "controllerProbeOverride", new Func<CancellationToken, Task<ControllerDiagnostics.Report>>(c => Task.FromResult(fresh)));
                Button(w, "controllerRefresh").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                PumpUntil(() => !Field<bool>(w, "controllerChecking"), "controller retry");
                late.SetResult(ControllerSnapshot()); Drain();
                Check(Object.ReferenceEquals(Field<ControllerDiagnostics.Report>(w, "controllerReport"), fresh) &&
                    Field<TextBox>(w, "controllerDetails").Text.Contains("partial results"), "late timed-out result overwrote the newer controller check");
                Console.WriteLine("PASS WINDOW controller timeout keeps retry/copy usable and rejects a late stale result (fake probe only)");
            }
            using (var f = new Fixture(root, false))
            {
                var w = f.Window;
                Set(w, "controllerProbeOverride", new Func<CancellationToken, Task<ControllerDiagnostics.Report>>(c =>
                    Task.FromException<ControllerDiagnostics.Report>(new IOException(@"C:\Users\private-person\secret-serial failure"))));
                Button(w, "controllerRefresh").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                PumpUntil(() => !Field<bool>(w, "controllerChecking"), "controller failure");
                Check(Field<TextBlock>(w, "controllerState").Text == new Strings()["controllerFailed"] &&
                    !Field<TextBox>(w, "controllerDetails").Text.Contains("private-person"), "controller exception leaked its raw message");
                Set(w, "controllerCopyOverride", new Action<string>(value => { throw new InvalidOperationException("Fixture clipboard busy"); }));
                Click(w, Button(w, "controllerCopy"));
                Check(Field<TextBlock>(w, "controllerState").Text == new Strings()["controllerCopyFailed"] && Button(w, "controllerCopy").IsEnabled,
                    "clipboard failure stranded the report or hid retry guidance");
                Console.WriteLine("PASS WINDOW controller probe and clipboard failures stay localized, private and retryable (fake probe/clipboard)");
            }
            RunControls(root);
        Console.WriteLine("Offscreen WPF checks passed; no window was shown and no helper/game process was started.");
        }
        finally { SynchronizationContext.SetSynchronizationContext(previousContext); }
    }
}
