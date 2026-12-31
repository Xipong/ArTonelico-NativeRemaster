using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Media.Animation;
using Forms = System.Windows.Forms;

[assembly: AssemblyTitle("Ar tonelico · Native Remaster")]
[assembly: AssemblyProduct("Elemia")]
[assembly: AssemblyVersion("0.1.5.0")]

namespace Elemia
{
    internal sealed class Shell
    {
        const string Feed = "https://github.com/Xipong/ArTonelico-NativeRemaster/releases/download/alpha/";
        static readonly string Root = AppDomain.CurrentDomain.BaseDirectory;
        static string Local(string name) => Path.Combine(Root, name);
        static Stream Resource(string name) => Assembly.GetExecutingAssembly().GetManifestResourceStream(name);
        readonly Window window;
        readonly TextBox source;
        readonly Grid panel, picker;
        readonly TextBlock message, note;
        readonly List<Channel> channels = new List<Channel>();
        readonly List<Edition> editions = new List<Edition>();
        Edition current;
        bool playing, exiting;
        CancellationTokenSource active;

        T UI<T>(string name) where T : FrameworkElement => (T)window.FindName(name);
        Button Button(string name) => UI<Button>(name);
        TextBlock Text(string name) => UI<TextBlock>(name);
        static string Spaced(string label) => string.Join("\u2009", label.ToCharArray());

        [STAThread]
        static int Main(string[] args)
        {
            try
            {
                if (Updates.HandleStartup(args)) return 0;
                var app = new Application();
                var shell = new Shell();
                return app.Run(shell.window);
            }
            catch (Exception ex)
            {
                MessageBox.Show(ex.GetBaseException().Message, "Не удалось открыть Elemia", MessageBoxButton.OK, MessageBoxImage.Error);
                return 1;
            }
        }

        internal Shell()
        {
            using (var stream = Resource("Shell.xaml")) window = (Window)XamlReader.Load(stream);
            var area = SystemParameters.WorkArea;
            double scale = Math.Min(1, Math.Min(area.Width / 1120, area.Height / 660));
            window.Width = 1120 * scale;
            window.Height = 660 * scale;
            using (var stream = Resource("SolCiel.jpg"))
                UI<Image>("Sky").Source = BitmapFrame.Create(stream, BitmapCreateOptions.None, BitmapCacheOption.OnLoad);
            using (var stream = Resource("Mist.png")) new Atmosphere(window, UI<Canvas>("Air"), stream);
            Text("Brand").Text = Spaced("NATIVE REMASTER");
            Text("Subtitle").Text = Spaced("MELODY OF ELEMIA");
            source = UI<TextBox>("Source");
            panel = UI<Grid>("Panel");
            picker = UI<Grid>("Picker");
            message = Text("Message");
            note = Text("Note");
            Button("Minimize").Click += (_, __) => window.WindowState = WindowState.Minimized;
            Button("Exit").Click += (_, __) => window.Close();
            window.Closing += (_, e) => {
                if (active == null || exiting) return;
                active.Cancel();
                note.Text = "Дождитесь завершения операции.";
                e.Cancel = true;
            };
            window.MouseLeftButtonDown += (_, e) => {
                if (e.ButtonState == MouseButtonState.Pressed && e.GetPosition(window).Y < 100 * scale) window.DragMove();
            };
            window.PreviewKeyDown += (_, e) => {
                if (e.Key != Key.Escape) return;
                if (picker.IsVisible) TogglePicker(false);
                else if (active != null) active.Cancel();
                else if (panel.IsVisible) TogglePanel(false);
                e.Handled = true;
            };
            Button("Folder").Click += (_, __) => {
                try { Process.Start(new ProcessStartInfo(Root) { UseShellExecute = true })?.Dispose(); }
                catch (Exception ex) { message.Text = ex.Message; }
            };
            LoadEditions();
            Button("Mode").Click += (_, __) => TogglePicker(true);
            picker.MouseLeftButtonDown += (_, e) => { if (e.OriginalSource == picker) { TogglePicker(false); e.Handled = true; } };
            window.Deactivated += (_, __) => { if (picker.IsVisible) TogglePicker(false); };
            Button("Play").Click += async (_, __) => await Play();
            Button("Manage").Click += (_, __) => TogglePanel(true);
            Button("Back").Click += (_, __) => TogglePanel(false);
            channels.Add(new Channel(this, false));
            channels.Add(new Channel(this, true));
            source.TextChanged += (_, __) => {
                foreach (var channel in channels) channel.ClearOffer();
                Text("Location").Text = source.Text.Trim() == Feed ? "GitHub  ·  Альфа" : source.Text.Trim();
                Text("Location").ToolTip = source.Text;
                note.Text = "";
            };
            foreach (var channel in channels) channel.Reset();
            source.Text = Preference("source", Feed);
            source.KeyDown += (_, e) => {
                if (e.Key != Key.Enter) return;
                e.Handled = true;
                Button("Change").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
            };
            Button("Change").Click += (_, __) => {
                var editor = UI<StackPanel>("Editor");
                if (editor.IsVisible)
                {
                    var address = source.Text.Trim();
                    if (!System.Text.RegularExpressions.Regex.IsMatch(address, @"^[a-zA-Z]:[\\/]") &&
                        (!Uri.TryCreate(address, UriKind.Absolute, out var url) || url.Scheme != "https" ||
                         url.UserInfo != "" || url.Query != "" || url.Fragment != ""))
                    { note.Text = "Укажите полный путь к папке или адрес HTTPS."; return; }
                    note.Text = Save("source", address);
                    editor.Visibility = Visibility.Collapsed;
                    Button("Change").Content = "Изменить";
                    Button("Change").Focus();
                }
                else
                {
                    Button("Change").Content = "Сохранить";
                    editor.Visibility = Visibility.Visible;
                    source.Focus();
                    source.SelectAll();
                }
            };
            Button("DefaultFeed").Click += (_, __) => source.Text = Feed;
            Button("Browse").Click += (_, __) => {
                using (var dialog = new Forms.FolderBrowserDialog { Description = "Папка с подписанными обновлениями Elemia", ShowNewFolderButton = false })
                    if (dialog.ShowDialog() == Forms.DialogResult.OK) source.Text = dialog.SelectedPath;
            };
            Refresh();
        }

        static string Preference(string key, string fallback)
        {
            try
            {
                string value = File.ReadAllText(Local("user-data/elemia-" + key + ".txt")).Trim();
                if (value.Length > 0 || key == "edition") return value;
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
            return fallback;
        }

        static string Save(string key, string value)
        {
            try
            {
                Directory.CreateDirectory(Local("user-data"));
                File.WriteAllText(Local("user-data/elemia-" + key + ".txt"), value);
                return "";
            }
            catch (Exception) { return "Не удалось сохранить выбор в user-data."; }
        }

        sealed class Edition
        {
            internal string Label, Args;
            internal Button Choice;
        }

        void AddEdition(string label, string args)
        {
            var choice = new Button { HorizontalContentAlignment = HorizontalAlignment.Left };
            System.Windows.Automation.AutomationProperties.SetName(choice, label);
            var edition = new Edition { Label = label, Args = args, Choice = choice };
            choice.Click += (_, __) => {
                Select(edition);
                message.Text = Save("edition", edition.Args);
                TogglePicker(false);
            };
            editions.Add(edition);
            UI<StackPanel>("Choices").Children.Add(choice);
        }

        void LoadEditions()
        {
            // Mirror the shipped shortcuts, not pack parsing or renderer preferences.
            // Explicitly clear any configured translation when playing stock Japanese.
            string jp = "--language japanese --resource-pack " + (File.Exists(Local("Japanese.at1pack")) ? "Japanese.at1pack" : "\"\"");
            AddEdition("日本語", jp);
            if (File.Exists(Local("English.at1pack"))) AddEdition("English", "--resource-pack English.at1pack");
            const string ru = "--language ru-opening";
            if (File.Exists(Local("Russian.at1pack"))) AddEdition("Русский", ru + " --resource-pack Russian.at1pack");
            else if (File.Exists(Local("localization/ru-opening/opening.at1ru")) && File.Exists(Local("localization/ru-opening/basic-ui.at1ui")))
                AddEdition("Русский · пролог", ru);
            if (File.Exists(Local("Russian-NoHD.at1pack"))) AddEdition("Русский · без HD", ru + " --resource-pack Russian-NoHD.at1pack");
            AddEdition("Из настроек игры", "");
            string saved = Preference("edition", jp);
            Select(editions.FirstOrDefault(e => e.Args == saved) ?? editions[0]);
        }

        void Select(Edition edition)
        {
            current = edition;
            Text("ModeLabel").Text = current.Label;
            System.Windows.Automation.AutomationProperties.SetName(Button("Mode"), "Язык игры: " + current.Label);
            foreach (var item in editions)
            {
                item.Choice.Background = item == current ? new SolidColorBrush(Color.FromRgb(224, 240, 236)) : Brushes.Transparent;
                item.Choice.Content = new DockPanel {
                    Children = {
                        new TextBlock { Text = item.Label, Width = 186 },
                        new TextBlock { Text = item == current ? "✓" : "", Foreground = (Brush)window.FindResource("Accent") }
                    }
                };
            }
        }

        void TogglePicker(bool show)
        {
            picker.Visibility = show ? Visibility.Visible : Visibility.Collapsed;
            UI<Canvas>("Home").IsEnabled = !show;
            Button("Play").IsDefault = !show;
            (show ? current.Choice : Button("Mode")).Focus();
        }

        void TogglePanel(bool show)
        {
            if (active != null) return;
            var zoom = (ScaleTransform)UI<Grid>("Landscape").RenderTransform;
            double target = show ? 660d / 558 : 1;
            zoom.ScaleX = zoom.ScaleY = target;
            panel.Visibility = show ? Visibility.Visible : Visibility.Collapsed;
            if (show && SystemParameters.ClientAreaAnimation)
            {
                var content = UI<Border>("Sheet");
                var position = new TranslateTransform();
                content.RenderTransform = position;
                position.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(-12, 0, TimeSpan.FromMilliseconds(170)) {
                    EasingFunction = new QuadraticEase { EasingMode = EasingMode.EaseOut }
                });
            }
            UI<Canvas>("Home").Visibility = show ? Visibility.Hidden : Visibility.Visible;
            Button("Play").IsDefault = !show;
            (show ? Button("Back") : Button("Manage")).Focus();
        }

        void Refresh()
        {
            Button("Play").IsEnabled = Button("Mode").IsEnabled = Button("Manage").IsEnabled = !playing;
            Text("PlayLabel").Text = playing ? "В игре" : "Играть";
        }

        internal ProcessStartInfo GameStart() => new ProcessStartInfo(Local("ArTonelico.exe"), current.Args) {
            UseShellExecute = false, WorkingDirectory = Root
        };

        async Task Play()
        {
            if (playing || picker.IsVisible || panel.IsVisible) return;
            if (!File.Exists(Local("ArTonelico.exe"))) { message.Text = "Поместите Elemia.exe рядом с ArTonelico.exe в папке PLAYER."; return; }
            if (!File.Exists(Local("game-data/system/memory.at1data")) || !File.Exists(Local("game-data/disc.at1layout")))
            { message.Text = "В game-data не хватает данных SLPS-25604. Повторите импорт японского диска."; return; }
            message.Text = "";
            playing = true;
            Refresh();
            try
            {
                using (var game = Process.Start(GameStart()))
                {
                    window.WindowState = WindowState.Minimized;
                    await Task.Run(() => game.WaitForExit());
                    if (game.ExitCode != 0) message.Text = "Игра завершилась с кодом " + game.ExitCode + ". Проверьте пакет и журнал в user-data\\logs.";
                }
            }
            catch (Exception ex) { message.Text = ex.Message; }
            finally
            {
                playing = false;
                if (window.IsVisible) { window.WindowState = WindowState.Normal; Refresh(); }
            }
        }

        sealed class Channel
        {
            readonly Shell owner;
            readonly bool launcher;
            readonly TextBlock detail;
            internal readonly Button Action;
            Offer offer;

            internal Channel(Shell shell, bool self)
            {
                owner = shell;
                launcher = self;
                var row = new DockPanel { Height = 104 };
                var title = new TextBlock { Text = self ? "Лаунчер" : "Движок", FontSize = 20, FontWeight = FontWeights.SemiBold };
                detail = new TextBlock { Foreground = (Brush)shell.window.FindResource("Dim"), FontSize = 15, Margin = new Thickness(0,4,0,0) };
                Action = new Button { Style = (Style)shell.window.FindResource("Action"), Width = 205 };
                System.Windows.Automation.AutomationProperties.SetAutomationId(Action, self ? "LauncherUpdate" : "EngineUpdate");
                DockPanel.SetDock(Action, Dock.Right);
                row.Children.Add(Action);
                row.Children.Add(new System.Windows.Shapes.Path {
                    VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0,0,20,0),
                    Stroke = (Brush)shell.window.FindResource("Accent"), StrokeThickness = 1.65,
                    StrokeLineJoin = PenLineJoin.Round,
                    Data = (Geometry)shell.window.FindResource(self ? "LauncherMark" : "EngineMark")
                });
                row.Children.Add(new StackPanel { VerticalAlignment = VerticalAlignment.Center, Children = { title, detail } });
                shell.UI<StackPanel>("Rows").Children.Add(new Border { BorderThickness = new Thickness(0,1,0,0), BorderBrush = new SolidColorBrush(Color.FromRgb(217,217,207)), Child = row });
                Action.Click += async (_, __) => await shell.Run(this);
            }

            internal void ClearOffer() { if (offer != null) Reset(); }

            internal void Reset()
            {
                offer = null;
                detail.Text = Updates.Installed(launcher);
                SetBusy(null);
            }

            internal async Task Execute(string location, IProgress<string> progress, CancellationToken token)
            {
                if (offer == null)
                {
                    offer = await Updates.CheckAsync(launcher, location, progress, token);
                    if (offer == null) { owner.note.Text = "Новых версий нет."; return; }
                    detail.Text = Updates.Installed(launcher) + "  →  " + offer.Version;
                    owner.note.Text = launcher ? "После обновления лаунчер перезапустится." : "Перед обновлением закройте игру. Сохранения и пакеты останутся на месте.";
                    return;
                }
                bool restart = await Updates.InstallAsync(offer, progress, token);
                if (restart) { owner.exiting = true; owner.window.Close(); return; }
                Reset();
                owner.Refresh();
                owner.note.Text = "Движок обновлён.";
            }

            internal void SetBusy(Channel selected)
            {
                Action.IsEnabled = selected == null || selected == this;
                if (offer != null && selected != this)
                {
                    Action.Background = (Brush)owner.window.FindResource("Accent");
                    Action.Foreground = Brushes.White;
                }
                else
                {
                    Action.ClearValue(Control.BackgroundProperty);
                    Action.ClearValue(Control.ForegroundProperty);
                }
                Action.Content = selected == this ? "Отменить" : offer == null ? "Проверить" : "Обновить · " + (offer.Bytes / 1048576d).ToString("0.#") + " МБ";
            }
        }

        void SetBusy(Channel selected)
        {
            source.IsEnabled = Button("Change").IsEnabled = Button("Browse").IsEnabled = Button("Back").IsEnabled = Button("DefaultFeed").IsEnabled = selected == null;
            foreach (var channel in channels) channel.SetBusy(selected);
        }

        async Task Run(Channel selected)
        {
            if (active != null) { active.Cancel(); return; }
            note.Text = "";
            string location = source.Text.Trim();
            if (location.StartsWith("https://", StringComparison.OrdinalIgnoreCase) && !location.EndsWith("/")) location += "/";
            SetBusy(selected);
            using (var operation = active = new CancellationTokenSource())
            {
                var progress = new Progress<string>(text => { if (active == operation) note.Text = text; });
                try
                {
                    await selected.Execute(location, progress, operation.Token);
                    if (UI<StackPanel>("Editor").IsVisible)
                    {
                        string warning = Save("source", location);
                        if (warning.Length > 0) note.Text += " " + warning;
                    }
                }
                catch (OperationCanceledException) { note.Text = "Операция отменена."; }
                catch (Exception ex) { selected.Reset(); note.Text = ex.Message; }
                finally { active = null; SetBusy(null); }
            }
        }
    }
}
