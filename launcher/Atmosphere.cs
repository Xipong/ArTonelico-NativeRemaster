using System;
using Stream = System.IO.Stream;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;

namespace Elemia
{
    // All coordinates are in the illustration's 1120 x 558 space, including during the update zoom.
    internal sealed class Atmosphere
    {
        readonly Canvas layer;
        readonly Storyboard loop = new Storyboard();
        readonly Random random = new Random(136);
        bool started;

        public Atmosphere(Window window, Canvas layer, Stream mist)
        {
            this.layer = layer;
            if (!SystemParameters.ClientAreaAnimation || SystemParameters.HighContrast) return;
            Timeline.SetDesiredFrameRate(loop, 24);
            var bank = BitmapFrame.Create(mist, BitmapCreateOptions.None, BitmapCacheOption.OnLoad);
            bank.Freeze();
            // Two depths of wind shear. Only the mist moves, never the land or controls.
            for (int i = 0; i < 2; i++)
            {
                var image = new Image { Source = bank, Width = 1400, Height = 174, Opacity = i == 0 ? .57 : .32, Stretch = Stretch.Fill };
                Add(image, -140, i == 0 ? 397 : 376);
                var shift = new TranslateTransform();
                image.RenderTransform = shift;
                double drift = i == 0 ? 118 : 76;
                Animate(image, TranslateTransform.XProperty, -drift, drift, i == 0 ? 26 : 39, 8);
            }
            var gold = Halo(Color.FromRgb(255,199,82));
            var white = Halo(Color.FromRgb(205,251,255));
            Pulse(790, 138, 116, 94, gold, 2.4, .45);
            Pulse(790, 138, 260, 6, white, 2.4, .45);
            Pulse(769, 465, 62, 42, gold, 3.2, 1.6);
            var cross = Geometry.Parse("M0,11 L9,10 11,0 13,10 22,11 13,12 11,22 9,12Z");
            cross.Freeze();
            foreach (var point in new[] {new Point(837,306), new Point(812,348), new Point(714,267),
                new Point(858,246), new Point(790,138), new Point(945,430), new Point(803,96)})
            {
                var star = new Path { Data = cross, Fill = Brushes.White, Width = 22, Height = 22, RenderTransformOrigin = new Point(.5,.5) };
                var scale = new ScaleTransform();
                star.RenderTransform = scale;
                Add(star,point.X-11,point.Y-11);
                double seconds = 1.8 + random.NextDouble()*1.7, phase = random.NextDouble()*5;
                Animate(star, UIElement.OpacityProperty, 0, .93, seconds, phase);
                Animate(star, ScaleTransform.ScaleXProperty, .1, 1.1, seconds, phase);
                Animate(star, ScaleTransform.ScaleYProperty, .1, 1.7, seconds, phase);
            }
            // Small motes pass through the sunbeams, leaving the title clear.
            for (int i=0; i<36; i++)
            {
                double r = .8 + random.NextDouble()*2.2;
                var dot = new Ellipse { Width = r, Height = r, Fill = i%3==0 ? Brushes.PaleGoldenrod : Brushes.White };
                Add(dot,470+random.Next(691),105+random.Next(422));
                var offset = new TranslateTransform();
                dot.RenderTransform = offset;
                double duration = 6+random.NextDouble()*8, t = random.NextDouble()*duration;
                Animate(dot,UIElement.OpacityProperty,0,.92,duration/2,t);
                Animate(dot,TranslateTransform.XProperty,0,-random.Next(64,163),duration,t,false);
                Animate(dot,TranslateTransform.YProperty,0,-random.Next(24,75),duration,t,false);
            }
            window.Loaded += (_, __) => {
                loop.Begin(layer, true);
                started = true;
                Update(window);
            };
            window.StateChanged += (_, __) => Update(window);
            window.Closed += (_, __) => { if (started) loop.Remove(layer); };
        }

        void Update(Window window)
        {
            if (!started) return;
            if (window.WindowState == WindowState.Minimized) loop.Pause(layer);
            else loop.Resume(layer);
        }

        void Add(UIElement shape, double x, double y)
        {
            Canvas.SetLeft(shape, x);
            Canvas.SetTop(shape, y);
            layer.Children.Add(shape);
        }

        static RadialGradientBrush Halo(Color color)
        {
            var brush = new RadialGradientBrush();
            brush.GradientStops.Add(new GradientStop(Colors.White,0));
            brush.GradientStops.Add(new GradientStop(color,.18));
            color.A = 0;
            brush.GradientStops.Add(new GradientStop(color,1));
            brush.Freeze();
            return brush;
        }

        void Pulse(double x, double y, double w, double h, Brush brush, double duration, double phase)
        {
            var glow = new Ellipse { Width = w, Height = h, Fill = brush };
            Add(glow,x-w/2,y-h/2);
            Animate(glow,UIElement.OpacityProperty,.05,.54,duration,phase);
        }

        void Animate(UIElement target, DependencyProperty property, double from, double to,
                     double seconds, double phase, bool cycle = true)
        {
            var animation = new DoubleAnimation(from, to, TimeSpan.FromSeconds(seconds)) {
                AutoReverse = cycle, RepeatBehavior = RepeatBehavior.Forever,
                BeginTime = -TimeSpan.FromSeconds(phase),
                EasingFunction = cycle ? new SineEase { EasingMode = EasingMode.EaseInOut } : null
            };
            Storyboard.SetTarget(animation, target);
            // Target the element: WPF clones Freezable objects when the storyboard starts.
            var path = property == UIElement.OpacityProperty ? new PropertyPath(property)
                : new PropertyPath("(0).(1)", UIElement.RenderTransformProperty, property);
            Storyboard.SetTargetProperty(animation, path);
            loop.Children.Add(animation);
        }
    }
}
