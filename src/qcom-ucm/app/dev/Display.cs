using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media.Imaging;

namespace USB.App;

public sealed partial class MainWindow
{
    private void CloseDisplay(object sender, Microsoft.UI.Xaml.Input.DoubleTappedRoutedEventArgs e) => DisplaySwitch.IsOn = false;

    private async Task ShowDisplay(CancellationToken stop)
    {
        byte[] packet = new byte[65540];
        using var frame = new MemoryStream();
        var presenter = AppWindow.Presenter;
        var power = new Windows.System.Display.DisplayRequest();
        try
        {
            while (!stop.IsCancellationRequested)
            {
                if (!await Task.Run(() => driver.ReadFrame(packet, frame, stop)))
                {
                    if (Screen.Visibility == Visibility.Visible) break;
                    continue;
                }
                var image = new BitmapImage { DecodePixelWidth = 1600 };
                frame.Position = 0;
                await image.SetSourceAsync(frame.AsRandomAccessStream());
                if (stop.IsCancellationRequested) return;
                Picture.Source = image;
                if (Screen.Visibility == Visibility.Visible) continue;
                power.RequestActive();
                Screen.Visibility = Visibility.Visible;
                AppWindow.SetPresenter(AppWindowPresenterKind.FullScreen);
            }
        }
        finally
        {
            if (Screen.Visibility == Visibility.Visible)
            {
                AppWindow.SetPresenter(presenter);
                Screen.Visibility = Visibility.Collapsed;
                Picture.Source = null;
                power.RequestRelease();
            }
        }
        if (!stop.IsCancellationRequested) DisplaySwitch.IsOn = false;
    }
}
