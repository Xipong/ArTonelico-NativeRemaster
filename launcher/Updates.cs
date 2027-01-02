using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net.Http;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;

namespace Elemia
{
    internal sealed class Offer
    {
        internal string Version;
        internal long Bytes;
        internal bool Launcher;
        internal string Source, Hash;
        internal byte[] Catalog;
        internal string Package => (Launcher ? "launcher-" : "engine-") + Version + (Launcher ? ".exe" : ".zip");
    }

    internal static class Updates
    {
        internal const string App = "Elemia.exe", Game = "ArTonelico.exe", Receipt = "build-receipt.json";
        internal static readonly string[] Engine = { Game, "SDL2.dll", "libc++.dll", "libunwind.dll", "libwinpthread-1.dll", Receipt };
        internal const long Limit = 256L * 1024 * 1024;
        const string State = ".elemia-engine.cat", Worker = ".elemia-next.exe", Ticket = ".elemia-next.cat";
        const int CatalogLimit = 4096;
        static string Root(string name) => Path.Combine(AppDomain.CurrentDomain.BaseDirectory, name);
        static string Work(string name) => Root(Path.Combine(".elemia-update", name));
        static readonly string[] Targets = Engine.Concat(new[] { State }).ToArray();
        static readonly HttpClient Http = new HttpClient(new HttpClientHandler {
            AllowAutoRedirect = false, UseCookies = false, UseDefaultCredentials = false,
            SslProtocols = System.Security.Authentication.SslProtocols.Tls12
        });
        static InvalidOperationException Error(string text) => new InvalidOperationException(text);

        internal static string Digest(Stream stream)
        {
            using (var sha = SHA256.Create()) return Convert.ToBase64String(sha.ComputeHash(stream));
        }

        internal static Version Number(string text)
        {
            Version v;
            if (!Version.TryParse(text, out v) || v.Revision < 0 || v.ToString() != text || v <= new Version(0, 0, 0, 0))
                throw Error("Ожидается версия вида 1.0.0.1.");
            return v;
        }

        static Offer Verify(bool launcher, byte[] catalog, string source)
        {
            var invalid = Error("Подпись каталога недействительна. Проверьте источник обновлений.");
            if (catalog.Length > CatalogLimit) throw invalid;
            try
            {
                var lines = Encoding.ASCII.GetString(catalog).Split('\n');
                if (lines.Length != 2 || catalog.Any(b => b > 127)) throw invalid;
                using (var key = new RSACryptoServiceProvider(new CspParameters(24) { Flags = CspProviderFlags.CreateEphemeralKey }))
                using (var pub = Assembly.GetExecutingAssembly().GetManifestResourceStream("release.pub"))
                {
                    if (pub == null) throw Error("В лаунчере нет ключа обновлений. Установите официальную сборку.");
                    using (var reader = new BinaryReader(pub)) key.ImportCspBlob(reader.ReadBytes((int)pub.Length));
                    if (!key.PublicOnly || !key.VerifyData(Encoding.ASCII.GetBytes(lines[0]), "SHA256", Convert.FromBase64String(lines[1]))) throw invalid;
                }
                var parts = lines[0].Split(' ');
                long size;
                if (parts.Length != 5 || parts[0] != "Elemia/1" || parts[1] != (launcher ? "launcher" : "engine") ||
                    !long.TryParse(parts[3], NumberStyles.None, CultureInfo.InvariantCulture, out size) || size <= 0 || size > Limit) throw invalid;
                Number(parts[2]);
                return new Offer { Launcher = launcher, Version = parts[2], Bytes = size, Hash = parts[4], Catalog = catalog, Source = source };
            }
            catch (CryptographicException) { throw invalid; }
            catch (FormatException) { throw invalid; }
        }

        static byte[] ReadCatalog(string path)
        {
            using (var file = File.OpenRead(path))
            using (var reader = new BinaryReader(file)) return reader.ReadBytes(CatalogLimit + 1);
        }

        static Version Current(bool launcher)
        {
            if (launcher) return Assembly.GetExecutingAssembly().GetName().Version;
            try { return Number(Verify(false, ReadCatalog(Root(State)), null).Version); }
            catch (FileNotFoundException) { return new Version(0, 0, 0, 0); }
        }

        internal static string Installed(bool launcher)
        {
            try
            {
                var current = Current(launcher);
                if (launcher || current > new Version(0, 0, 0, 0)) return current.ToString();
                using (var reader = File.OpenText(Root(Receipt)))
                {
                    var data = new char[4096];
                    var match = Regex.Match(new string(data, 0, reader.ReadBlock(data, 0, data.Length)), "\"runtime_revision\"\\s*:\\s*\"([a-fA-F0-9]{40})\"");
                    if (match.Success) return match.Groups[1].Value.Substring(0, 8);
                }
            }
            catch (InvalidOperationException) { return "Проверьте установку"; }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
            return "Локальная сборка";
        }

        // The channel and the only permissible file name are derived locally, never from a URL in the feed.
        static async Task Fetch(string source, string name, Stream output, long max, CancellationToken token, IProgress<string> progress = null)
        {
            using (var timeout = CancellationTokenSource.CreateLinkedTokenSource(token))
            {
                timeout.CancelAfter(TimeSpan.FromMinutes(3));
                if (Regex.IsMatch(source ?? "", @"^[a-zA-Z]:[\\/]"))
                {
                    using (var file = File.OpenRead(Path.Combine(Path.GetFullPath(source), name)))
                        Copy(file, output, max, timeout.Token, progress);
                    return;
                }
                Uri uri;
                if (!Uri.TryCreate(source, UriKind.Absolute, out uri) || uri.Scheme != "https" || uri.UserInfo != "" ||
                    uri.Query != "" || uri.Fragment != "" || !source.EndsWith("/"))
                    throw Error("Укажите HTTPS-адрес папки с / на конце или полный путь к локальной папке.");
                using (var response = await Download(Http, new Uri(uri, name), timeout.Token))
                using (timeout.Token.Register(response.Dispose))
                {
                    int status = (int)response.StatusCode;
                    if (status == 404 && name.EndsWith(".cat")) throw Error("Обновления для этого канала пока не опубликованы.");
                    if (status != 200) throw Error("Источник вернул HTTP " + status + ". Проверьте адрес.");
                    using (var stream = await response.Content.ReadAsStreamAsync()) Copy(stream, output, max, timeout.Token, progress);
                }
            }
        }

        internal static async Task<HttpResponseMessage> Download(HttpClient client, Uri uri, CancellationToken token)
        {
            for (int i = 0; i <= 5; i++)
            {
                if (uri.Scheme != "https" || uri.UserInfo != "") throw Error("Допустима только защищённая загрузка по HTTPS.");
                var response = await client.GetAsync(uri, HttpCompletionOption.ResponseHeadersRead, token);
                int status = (int)response.StatusCode;
                if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) return response;
                using (response)
                {
                    var target = response.Headers.Location;
                    if (target == null || !Uri.TryCreate(uri, target, out uri)) throw Error("Источник указал неверный адрес загрузки.");
                }
            }
            throw Error("Слишком много перенаправлений. Проверьте источник обновлений.");
        }

        static long Copy(Stream input, Stream output, long max, CancellationToken token, IProgress<string> progress = null)
        {
            var buffer = new byte[81920];
            long total = 0;
            int n, percent = -1;
            while ((n = input.Read(buffer, 0, buffer.Length)) != 0)
            {
                token.ThrowIfCancellationRequested();
                if ((total += n) > max) throw Error("Превышен допустимый размер обновления.");
                output.Write(buffer, 0, n);
                if (progress != null && percent != total * 100 / max)
                {
                    percent = (int)(total * 100 / max);
                    progress.Report("Загрузка пакета: " + percent + " %");
                }
            }
            return total;
        }

        static Task<T> Run<T>(Func<Task<T>> job, CancellationToken token) => Task.Run(async () =>
        {
            try { return await job(); }
            catch (Exception) when (token.IsCancellationRequested) { throw new OperationCanceledException(token); }
            catch (OperationCanceledException) { throw Error("Время загрузки истекло. Повторите попытку."); }
            catch (ObjectDisposedException) { throw Error("Загрузка прервана. Повторите попытку."); }
            catch (HttpRequestException) { throw Error("Не удалось подключиться. Проверьте адрес и сеть."); }
            catch (System.ComponentModel.Win32Exception) { throw Error("Не удалось запустить обновление. Проверьте права на запуск Elemia.exe."); }
            catch (BadImageFormatException) { throw Error("Формат лаунчера не поддерживается. Проверьте источник обновлений."); }
            catch (ArgumentException) { throw Error("Проверьте путь к папке с обновлениями."); }
            catch (FileNotFoundException) { throw Error("Файл не найден. Проверьте папку обновлений и установку игры."); }
            catch (InvalidDataException) { throw Error("Архив повреждён. Получите пакет заново."); }
            catch (UnauthorizedAccessException) { throw Error("Нет доступа. Проверьте права на папки игры и обновлений."); }
            catch (IOException) { throw Error("Ошибка чтения или записи. Закройте игру и проверьте свободное место."); }
        }, token);

        internal static Task<Offer> CheckAsync(bool launcher, string source, IProgress<string> progress, CancellationToken token) => Run(async () =>
        {
            progress?.Report("Проверка каталога…");
            using (var catalog = new MemoryStream())
            {
                await Fetch(source, launcher ? "launcher.cat" : "engine.cat", catalog, CatalogLimit, token);
                var offer = Verify(launcher, catalog.ToArray(), source);
                return Number(offer.Version) > Current(launcher) ? offer : null;
            }
        }, token);

        static FileStream Lock()
        {
            try { return new FileStream(Root(".elemia-lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None, 1, FileOptions.DeleteOnClose); }
            catch (IOException) { throw Error("Уже идёт обновление. Дождитесь его завершения."); }
        }

        static void Validate(Stream input, Offer offer)
        {
            input.Position = 0;
            if (input.Length != offer.Bytes || Digest(input) != offer.Hash) throw Error("Контрольная сумма не совпала. Получите пакет заново.");
            input.Position = 0;
        }

        internal static Task<bool> InstallAsync(Offer offer, IProgress<string> progress, CancellationToken token) => Run(async () =>
        {
            offer = Verify(offer.Launcher, offer.Catalog, offer.Source);
            progress?.Report("Загрузка пакета…");
            using (var package = new FileStream(Root(".elemia-" + Guid.NewGuid().ToString("N")), FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None, 81920, FileOptions.DeleteOnClose))
            {
                await Fetch(offer.Source, offer.Package, package, offer.Bytes, token, progress);
                progress?.Report("Проверка целостности…");
                Validate(package, offer);
                using (Lock())
                {
                    Recover();
                    if (Number(offer.Version) <= Current(offer.Launcher)) throw Error("Версия уже установлена. Проверьте обновления заново.");
                    token.ThrowIfCancellationRequested();
                    if (offer.Launcher)
                    {
                        if (!string.Equals(Assembly.GetExecutingAssembly().Location, Root(App), StringComparison.OrdinalIgnoreCase) ||
                            Number(offer.Version) <= AssemblyName.GetAssemblyName(Root(App)).Version)
                            throw Error("Запустите актуальный Elemia.exe из папки игры.");
                        File.Delete(Root(Worker));
                        File.Delete(Root(Ticket));
                        using (var target = File.Open(Root(Worker), FileMode.CreateNew)) Copy(package, target, Limit, token);
                        using (var ticket = File.Open(Root(Ticket), FileMode.CreateNew)) ticket.Write(offer.Catalog, 0, offer.Catalog.Length);
                        using (var staged = File.OpenRead(Root(Worker)))
                        {
                            Validate(staged, offer);
                            if (AssemblyName.GetAssemblyName(Root(Worker)).Version != Number(offer.Version)) throw Error("Версия лаунчера не совпадает с каталогом.");
                            token.ThrowIfCancellationRequested();
                            Start(Worker, "--elemia-apply");
                        }
                        return true;
                    }
                    progress?.Report("Подготовка файлов движка…");
                    Directory.CreateDirectory(Work(""));
                    try
                    {
                        using (var zip = new ZipArchive(package, ZipArchiveMode.Read, true))
                        {
                            long remaining = Limit;
                            foreach (var entry in zip.Entries)
                            {
                                if (!Engine.Contains(entry.FullName) || entry.Length <= 0 || entry.Length > remaining || File.Exists(Work(entry.FullName)))
                                    throw Error("Неверный состав пакета движка.");
                                using (var input = entry.Open())
                                using (var file = File.Open(Work(entry.FullName), FileMode.CreateNew))
                                    if (Copy(input, file, entry.Length, token) != entry.Length) throw new InvalidDataException();
                                remaining -= entry.Length;
                            }
                            if (Engine.Any(name => name != Receipt && !File.Exists(Work(name)))) throw Error("Пакет движка неполный.");
                        }
                        using (var state = File.Open(Work(State), FileMode.CreateNew)) state.Write(offer.Catalog, 0, offer.Catalog.Length);
                        progress?.Report("Установка движка…");
                        token.ThrowIfCancellationRequested();
                        ApplyEngine();
                    }
                    finally { Recover(); }
                    return false;
                }
            }
        }, token);

        // Moving the old game first prevents launches until commit. Publishing the new EXE last is the commit point.
        static void ApplyEngine()
        {
            try { using (File.Open(Root(Game), FileMode.Open, FileAccess.ReadWrite, FileShare.None)) { } }
            catch (IOException) { throw Error("Закройте игру и повторите обновление."); }
            File.Move(Root(Game), Work("old-" + Game));
            if (!File.Exists(Work(Receipt)) && File.Exists(Root(Receipt))) File.Move(Root(Receipt), Work("old-" + Receipt));
            foreach (var name in Targets.Where(n => n != Game && File.Exists(Work(n))))
            {
                if (File.Exists(Root(name))) File.Replace(Work(name), Root(name), Work("old-" + name));
                else
                {
                    using (File.Open(Work("absent-" + name), FileMode.CreateNew)) { }
                    File.Move(Work(name), Root(name));
                }
            }
            File.Move(Work(Game), Root(Game));
        }

        static void Recover()
        {
            if (!Directory.Exists(Work(""))) return;
            if ((File.GetAttributes(Work("")) & FileAttributes.ReparsePoint) != 0) throw Error("Уберите ссылку .elemia-update из папки игры.");
            if (File.Exists(Work("old-" + Game)) && !File.Exists(Root(Game)))
            {
                foreach (var name in Targets.Where(n => n != Game))
                {
                    if (File.Exists(Work("absent-" + name))) File.Delete(Root(name));
                    else if (File.Exists(Work("old-" + name)))
                    {
                        if (File.Exists(Root(name))) File.Replace(Work("old-" + name), Root(name), null);
                        else File.Move(Work("old-" + name), Root(name));
                    }
                }
                File.Move(Work("old-" + Game), Root(Game));
            }
            foreach (var name in Targets)
            {
                File.Delete(Work(name));
                File.Delete(Work("old-" + name));
                File.Delete(Work("absent-" + name));
            }
            Directory.Delete(Work(""));
        }

        static void Start(string file, string arg)
        {
            using (var current = Process.GetCurrentProcess())
            using (Process.Start(new ProcessStartInfo(Root(file), arg + " " + current.Id) { UseShellExecute = false, WorkingDirectory = Root("") })) { }
        }

        static void WaitForExit(string pid)
        {
            try
            {
                using (var previous = Process.GetProcessById(int.Parse(pid, CultureInfo.InvariantCulture)))
                    if (!previous.WaitForExit(30000)) throw Error("Закройте второй экземпляр лаунчера.");
            }
            catch (ArgumentException) { } // already exited
        }

        static void ApplyLauncher()
        {
            var offer = Verify(true, ReadCatalog(Root(Ticket)), null);
            if (Current(true) != Number(offer.Version) || Current(true) <= AssemblyName.GetAssemblyName(Root(App)).Version)
                throw Error("Проверьте версию лаунчера.");
            string next = Root(".elemia-ready"), old = Root(".elemia-previous");
            File.Delete(next);
            File.Delete(old);
            using (var file = File.OpenRead(Root(Worker)))
            using (var target = File.Open(next, FileMode.CreateNew))
            {
                Validate(file, offer);
                file.CopyTo(target);
                Validate(target, offer);
            }
            try
            {
                File.Replace(next, Root(App), old);
                Start(App, "--elemia-restart");
            }
            catch
            {
                if (File.Exists(old))
                {
                    if (File.Exists(Root(App))) File.Replace(old, Root(App), null);
                    else File.Move(old, Root(App));
                }
                throw;
            }
        }

        internal static bool HandleStartup(string[] args)
        {
            bool worker = string.Equals(Assembly.GetExecutingAssembly().Location, Root(Worker), StringComparison.OrdinalIgnoreCase);
            try
            {
                if (worker || (args.Length == 2 && args[0] == "--elemia-restart"))
                {
                    if (args.Length != 2 || (worker && args[0] != "--elemia-apply")) return true;
                    WaitForExit(args[1]);
                }
                if (worker)
                {
                    using (Lock()) ApplyLauncher();
                    return true;
                }
                if (Directory.Exists(Work("")) || File.Exists(Root(Worker)))
                {
                    using (Lock())
                    {
                        Recover();
                        File.Delete(Root(Worker));
                        File.Delete(Root(Ticket));
                        File.Delete(Root(".elemia-previous"));
                        File.Delete(Root(".elemia-ready"));
                    }
                }
                return false;
            }
            catch (InvalidOperationException) { throw; }
            catch (Exception)
            {
                // Shell.Main owns GUI errors, including the worker process with no console.
                throw Error("Не удалось завершить обновление. Закройте игру и другие окна лаунчера, затем снова запустите Elemia.exe.");
            }
        }
    }
}
