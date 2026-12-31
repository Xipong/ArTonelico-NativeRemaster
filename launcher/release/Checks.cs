using System;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Threading;
using System.Threading.Tasks;

namespace Elemia
{
    internal static class Checks
    {
        static string feed;
        sealed class CancelDownload : IProgress<string>
        {
            internal readonly CancellationTokenSource Source = new CancellationTokenSource();
            public void Report(string text) { if (text.Contains("100 %")) Source.Cancel(); }
        }
        sealed class Redirect : HttpMessageHandler
        {
            internal int Calls;
            internal string Target;
            protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
            {
                Calls++;
                Assert(request.Method == HttpMethod.Get && request.Headers.Authorization == null);
                if (request.RequestUri.Host == "asset.example") return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK));
                var response = new HttpResponseMessage(HttpStatusCode.Redirect);
                response.Headers.Location = new Uri(Target, UriKind.RelativeOrAbsolute);
                return Task.FromResult(response);
            }
        }

        static void Redirects()
        {
            var handler = new Redirect();
            using (var client = new HttpClient(handler))
            {
                Action get = () => { using (var r = Updates.Download(client, new Uri("https://feed.example/engine.cat"), CancellationToken.None).GetAwaiter().GetResult()) Assert(r.IsSuccessStatusCode); };
                handler.Target = "https://asset.example/abc?sig=example";
                get();
                Assert(handler.Calls == 2);
                handler.Target = "http://asset.example/";
                Reject(get);
                handler.Target = "https://user@asset.example/";
                Reject(get);
                Assert(handler.Calls == 4);
                handler.Target = "loop";
                Reject(get);
                Assert(handler.Calls == 10);
            }
            Console.WriteLine("PASS HTTPS redirect policy (mock transport)");
        }

        static Offer Check(bool app = false) => Updates.CheckAsync(app, feed, null, CancellationToken.None).GetAwaiter().GetResult();
        static bool Install(Offer o) => Updates.InstallAsync(o, null, CancellationToken.None).GetAwaiter().GetResult();
        static void Assert(bool ok) { if (!ok) throw new Exception("Unexpected result"); }
        static void Reject(Action action)
        {
            try { action(); }
            catch (InvalidOperationException) { return; }
            throw new Exception("Invalid update accepted");
        }

        static int Main(string[] args)
        {
            try
            {
                if (args[0] == "dummy-game")
                {
                    Console.WriteLine("running");
                    Console.ReadLine();
                    return 0;
                }
                if (args[0] == "drop-test" && args[1].StartsWith("Elemia.Test.", StringComparison.Ordinal))
                {
                    using (var rsa = Release.Open(args[1], false)) rsa.PersistKeyInCsp = false;
                    return 0;
                }
                if (Updates.HandleStartup(args)) return 0;
                if (args[0] == "--elemia-restart")
                {
                    File.WriteAllText("restarted", Updates.Installed(true));
                    return 0;
                }
                feed = args[2];
                Redirects();
                File.WriteAllText(Updates.Receipt, "{\"runtime_revision\":\"" + new string('b', 40) + "\"}");
                Assert(Updates.Installed(false) == "bbbbbbbb" && Updates.Installed(true) == "1.0.0.0");
                var app = Check(true);
                var engine = Check();
                Assert(app.Version == engine.Version && engine.Bytes > 0);
                var catalog = Path.Combine(feed, "engine.cat");
                var package = Path.Combine(feed, engine.Package);
                var bytes = File.ReadAllBytes(package);
                File.WriteAllBytes(catalog, app.Catalog);
                Reject(() => Check());
                File.WriteAllText(catalog, File.ReadAllText(Path.Combine(feed, "launcher.cat")).Replace("launcher", "engine"));
                Reject(() => Check());
                File.WriteAllBytes(package, bytes.Reverse().ToArray());
                Reject(() => Install(engine));
                using (var key = Release.Open(args[1], false))
                using (var data = new MemoryStream())
                {
                    using (var zip = new ZipArchive(data, ZipArchiveMode.Create, true))
                    {
                        foreach (var name in Updates.Engine.Concat(new[] { "../saves.txt" }))
                            using (var file = zip.CreateEntry(name).Open()) file.WriteByte(42);
                    }
                    File.WriteAllBytes(catalog, Release.Sign(key, "engine", engine.Version, data));
                    File.WriteAllBytes(package, data.ToArray());
                    Reject(() => Install(Check()));
                    Assert(!File.Exists("saves.txt"));
                }
                File.WriteAllBytes(catalog, engine.Catalog);
                File.WriteAllBytes(package, bytes);
                Console.WriteLine("PASS signature, channel, package integrity and archive allowlist");
                var cancel = new CancelDownload();
                try
                {
                    Updates.InstallAsync(engine, cancel, cancel.Source.Token).GetAwaiter().GetResult();
                    throw new Exception("Cancellation ignored");
                }
                catch (OperationCanceledException) { Assert(Updates.Installed(false) == "bbbbbbbb"); }
                Console.WriteLine("PASS progress and cancellation before install");
                File.Copy(Updates.App, Updates.Game, true);
                using (var game = Process.Start(new ProcessStartInfo(Path.GetFullPath(Updates.Game), "dummy-game")
                    { UseShellExecute = false, RedirectStandardInput = true, RedirectStandardOutput = true, CreateNoWindow = true }))
                {
                    Assert(game.StandardOutput.ReadLine() == "running");
                    try { Reject(() => Install(engine)); }
                    finally { game.StandardInput.Close(); Assert(game.WaitForExit(5000)); }
                }
                File.WriteAllText(Updates.Game, "1.0.0.0");
                using (File.Open("libunwind.dll", FileMode.Open, FileAccess.Read, FileShare.None)) Reject(() => Install(engine));
                foreach (var name in Updates.Engine.Where(n => n != Updates.Receipt)) Assert(File.ReadAllText(name) == "1.0.0.0");
                Assert(!Directory.Exists(".elemia-update") && Updates.Installed(false) == "bbbbbbbb");
                Directory.CreateDirectory(".elemia-update");
                File.Move(Updates.Game, ".elemia-update/old-" + Updates.Game);
                File.Move("SDL2.dll", ".elemia-update/old-SDL2.dll");
                File.WriteAllText("SDL2.dll", "partial");
                Assert(!Updates.HandleStartup(args) && File.ReadAllText("SDL2.dll") == "1.0.0.0" && File.Exists(Updates.Game));
                Console.WriteLine("PASS game lock, late DLL failure rollback and startup recovery");
                Assert(!Install(engine) && Check() == null && Updates.Installed(false) == "1.0.0.1");
                Assert(!File.Exists(Updates.Receipt));
                Reject(() => Install(engine));
                using (var key = Release.Open(args[1], false))
                using (var data = new MemoryStream(bytes)) File.WriteAllBytes(catalog, Release.Sign(key, "engine", "1.0.0.0", data));
                Assert(Check() == null);
                foreach (var name in Updates.Engine.Where(n => n != Updates.Receipt)) Assert(File.ReadAllText(name) == "1.0.0.1");
                Assert(!File.Exists("saves.txt") && Check(true) != null);
                Console.WriteLine("PASS independent install, replay and downgrade refusal");
                Assert(Install(app));
                return 0;
            }
            catch (Exception ex) { Console.Error.WriteLine(ex); return 1; }
        }
    }
}
