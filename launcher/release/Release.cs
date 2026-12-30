using System;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;

namespace Elemia
{
    // Publisher only. Never include this source in the distributed launcher.
    internal static class Release
    {
        internal static RSACryptoServiceProvider Open(string name, bool create)
        {
            if (string.IsNullOrWhiteSpace(name)) throw new ArgumentException("Укажите имя контейнера ключа.");
            var parameters = new CspParameters(24) {
                KeyContainerName = name, KeyNumber = (int)KeyNumber.Signature,
                Flags = create ? CspProviderFlags.UseNonExportableKey : CspProviderFlags.UseExistingKey
            };
            var rsa = new RSACryptoServiceProvider(3072, parameters);
            if (rsa.KeySize != 3072 || rsa.CspKeyContainerInfo.Exportable || rsa.PublicOnly)
            {
                rsa.Dispose();
                throw new InvalidOperationException("Требуется неэкспортируемый ключ RSA-3072 текущего пользователя.");
            }
            return rsa;
        }

        static void Build(bool launcher, Version number, string input, Stream output, RSACryptoServiceProvider key)
        {
            if (launcher)
            {
                var path = Path.Combine(input, Updates.App);
                var image = File.ReadAllBytes(path);
                var assembly = Assembly.ReflectionOnlyLoad(image);
                if (assembly.GetName().Version != number) throw new InvalidOperationException("AssemblyVersion не совпадает с версией выпуска.");
                using (var pub = assembly.GetManifestResourceStream("release.pub"))
                {
                    var blob = key.ExportCspBlob(false);
                    if (pub == null || pub.Length != blob.Length || !new BinaryReader(pub).ReadBytes(blob.Length).SequenceEqual(blob))
                        throw new InvalidOperationException("Встроенный ключ лаунчера не соответствует ключу выпуска.");
                }
                output.Write(image, 0, image.Length);
                return;
            }
            long remaining = Updates.Limit;
            using (var zip = new ZipArchive(output, ZipArchiveMode.Create, true))
            {
                foreach (var name in Updates.Engine)
                {
                    var path = Path.Combine(input, name);
                    if (name == Updates.Receipt && !File.Exists(path)) continue;
                    using (var data = File.OpenRead(path))
                    using (var entry = zip.CreateEntry(name).Open())
                    {
                        if (data.Length <= 0 || (remaining -= data.Length) < 0) throw new InvalidDataException("Проверьте размер файлов движка.");
                        data.CopyTo(entry);
                    }
                }
            }
        }

        internal static byte[] Sign(RSACryptoServiceProvider key, string kind, string version, Stream package)
        {
            package.Position = 0;
            if (package.Length <= 0 || package.Length > Updates.Limit) throw new InvalidDataException("Недопустимый размер пакета.");
            var text = string.Join(" ", "Elemia/1", kind, version, package.Length.ToString(CultureInfo.InvariantCulture), Updates.Digest(package));
            var signature = key.SignData(Encoding.ASCII.GetBytes(text), "SHA256");
            return Encoding.ASCII.GetBytes(text + "\n" + Convert.ToBase64String(signature));
        }

        static int Main(string[] args)
        {
            try
            {
                if (args.Length == 3 && (args[0] == "key" || args[0] == "public"))
                {
                    using (var key = Open(args[1], args[0] == "key")) File.WriteAllBytes(args[2], key.ExportCspBlob(false));
                    return 0;
                }
                if (args.Length != 6 || args[0] != "sign" || (args[2] != "launcher" && args[2] != "engine"))
                    throw new ArgumentException("Release key|public CONTAINER release.pub | Release sign CONTAINER launcher|engine 1.0.0.1 INPUT FEED");
                var number = Updates.Number(args[3]);
                var offer = new Offer { Launcher = args[2] == "launcher", Version = args[3] };
                Directory.CreateDirectory(args[5]);
                var dest = Path.Combine(args[5], offer.Package);
                var catalog = Path.Combine(args[5], args[2] + ".cat");
                string temp = dest + ".tmp-" + Guid.NewGuid().ToString("N");
                try
                {
                    using (var key = Open(args[1], false))
                    using (var file = File.Open(temp, FileMode.CreateNew))
                    {
                        Build(offer.Launcher, number, args[4], file, key);
                        File.WriteAllBytes(temp + ".cat", Sign(key, args[2], offer.Version, file));
                    }
                    File.Move(temp, dest); // never overwrite an existing version
                    if (File.Exists(catalog)) File.Replace(temp + ".cat", catalog, null);
                    else File.Move(temp + ".cat", catalog);
                }
                finally { File.Delete(temp); File.Delete(temp + ".cat"); }
                return 0;
            }
            catch (Exception e) { Console.Error.WriteLine(e.Message); return 1; }
        }
    }
}
