using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace Elemia
{
    // Run in a disposable output directory. The installed PLAYER is only used for --dry-run.
    internal static class Interface
    {
        static Window window;
        static T Get<T>(string name) => (T)window.FindName(name);
        static void Click(Button button)
        {
            if (!button.IsEnabled || !button.IsVisible) throw new Exception("Unavailable: " + button.Content);
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            window.UpdateLayout();
        }

        static void Capture(string name)
        {
            window.UpdateLayout();
            var canvas = new RenderTargetBitmap((int)window.Width, (int)window.Height, 96, 96, PixelFormats.Pbgra32);
            canvas.Render(window);
            var png = new PngBitmapEncoder();
            png.Frames.Add(BitmapFrame.Create(canvas));
            using (var file = File.Create(name + ".png")) png.Save(file);
        }

        static void CheckWind()
        {
            var sky = Get<Canvas>("Air");
            if (!SystemParameters.ClientAreaAnimation || SystemParameters.HighContrast)
            {
                if (sky.Children.Count != 0) throw new Exception("Expected a still illustration");
                return;
            }
            var bank = sky.Children.OfType<Image>().First();
            double Position() => bank.RenderTransform.Value.OffsetX;
            void Settle()
            {
                var frame = new DispatcherFrame();
                var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(240) };
                timer.Tick += (_, __) => { timer.Stop(); frame.Continue = false; };
                timer.Start();
                Dispatcher.PushFrame(frame);
            }
            var star = sky.Children.OfType<System.Windows.Shapes.Path>().First();
            var mote = sky.Children.OfType<System.Windows.Shapes.Ellipse>().Last();
            double initial = Position(), size = star.RenderTransform.Value.M11;
            double drift = mote.RenderTransform.Value.OffsetY;
            Settle();
            if (initial == Position()) throw new Exception("Cloud bank did not move");
            if (size == star.RenderTransform.Value.M11 || drift == mote.RenderTransform.Value.OffsetY)
                throw new Exception("Glints or motes did not animate");
            window.WindowState = WindowState.Minimized;
            Settle();
            double paused = Position();
            Settle();
            if (paused != Position()) throw new Exception("Animation did not pause");
            window.WindowState = WindowState.Normal;
            Settle();
            if (paused == Position()) throw new Exception("Animation did not resume");
            Console.WriteLine("PASS cloud drift, minimize, resume");
        }

        [STAThread]
        static void Main(string[] args)
        {
            string root = args.Single();
            foreach (var name in new[] { "Japanese.at1pack", "English.at1pack", "Russian.at1pack", "Russian-NoHD.at1pack", "build-receipt.json" })
                if (File.Exists(Path.Combine(root, name))) File.Copy(Path.Combine(root, name), name);
            var app = new Application();
            var type = Assembly.LoadFrom("Elemia.exe").GetType("Elemia.Shell", true);
            var shell = Activator.CreateInstance(type, true);
            const BindingFlags members = BindingFlags.Instance | BindingFlags.NonPublic;
            window = (Window)type.GetField("window", members).GetValue(shell);
            window.ShowInTaskbar = window.ShowActivated = false;
            window.WindowStartupLocation = WindowStartupLocation.Manual;
            window.Left = window.Top = -20000;
            window.Dispatcher.BeginInvoke(DispatcherPriority.ApplicationIdle, new Action(() => Test(type, root, shell, members)));
            app.Run(window);
        }

        static void Test(Type type, string root, object shell, BindingFlags members)
        {
            CheckWind();
            Capture("Home");
            Click(Get<Button>("Play"));
            if (!Get<TextBlock>("Message").Text.Contains("ArTonelico.exe")) throw new Exception("Missing engine");
            var labels = Get<StackPanel>("Choices").Children.OfType<Button>().Select(b => System.Windows.Automation.AutomationProperties.GetName(b)).ToArray();
            if (labels[0] != "日本語" || labels.Contains("English") != File.Exists("English.at1pack") ||
                labels.Contains("Русский") != File.Exists("Russian.at1pack")) throw new Exception("Language names or installed editions");
            foreach (Button button in Get<StackPanel>("Choices").Children)
            {
                Click(Get<Button>("Mode"));
                Click(button);
                var info = (ProcessStartInfo)type.GetMethod("GameStart", members).Invoke(shell, null);
                var name = System.Windows.Automation.AutomationProperties.GetName(button);
                if (Get<TextBlock>("ModeLabel").Text != name || (name == "English" && info.Arguments != "--resource-pack English.at1pack"))
                    throw new Exception("Wrong language selection: " + name);
                if (info.WorkingDirectory != AppDomain.CurrentDomain.BaseDirectory || info.FileName != Path.GetFullPath("ArTonelico.exe"))
                    throw new Exception("Wrong game path");
                info.FileName = Path.Combine(root, "ArTonelico.exe");
                info.WorkingDirectory = root;
                info.Arguments += " --dry-run";
                info.RedirectStandardOutput = info.CreateNoWindow = true;
                using (var game = Process.Start(info))
                {
                    string text = game.StandardOutput.ReadToEnd();
                    game.WaitForExit();
                    if (game.ExitCode != 0 || !text.Contains("\"ok\":true") || !text.Contains("card.ps2"))
                        throw new Exception(info.Arguments + ": " + text.Substring(0, Math.Min(text.Length, 200)));
                    Console.WriteLine("PLAYER accepted " + info.Arguments);
                }
            }
            Click(Get<Button>("Manage"));
            // Capture the settled destination, not an intermediate animation frame.
            Get<Border>("Sheet").RenderTransform = Transform.Identity;
            if (Get<Grid>("Landscape").RenderSize.Height * ((ScaleTransform)Get<Grid>("Landscape").RenderTransform).ScaleY < 659.9)
                throw new Exception("Artwork does not cover the update pane");
            Capture("Updates");
            Click(Get<Button>("Change"));
            Capture("Source");
            Get<TextBox>("Source").Text = Environment.CurrentDirectory;
            Click(Get<Button>("Change"));
            if (Get<StackPanel>("Editor").IsVisible || File.ReadAllText("user-data/elemia-source.txt") != Environment.CurrentDirectory)
                throw new Exception("Failed to save local source");
            var check = (Button)((DockPanel)((Border)Get<StackPanel>("Rows").Children[0]).Child).Children[0];
            Click(check);
            var timer = Stopwatch.StartNew();
            while (!Get<Button>("Back").IsEnabled && timer.ElapsedMilliseconds < 3000)
                window.Dispatcher.Invoke(DispatcherPriority.Background, new Action(() => {}));
            if (!Get<Button>("Back").IsEnabled || !Get<TextBlock>("Note").Text.Contains("Файл не найден")) throw new Exception("Missing feed feedback");
            Click(Get<Button>("Back"));
            Click(Get<Button>("Mode"));
            Click((Button)Get<StackPanel>("Choices").Children[0]);
            if (!File.ReadAllText("user-data/elemia-edition.txt").StartsWith("--language japanese"))
                throw new Exception("Edition was not persisted");
            window.Width = 840;
            window.Height = 495;
            Click(Get<Button>("Mode"));
            Capture("Editions");
            window.Close();
        }
    }
}
