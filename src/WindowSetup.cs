using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using System.Runtime.InteropServices;
using Windows.Graphics;
using WinRT.Interop;

internal static class WindowSetup
{
    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(nint hwnd);

    internal static double DpiScale(this Window window) => GetDpiForWindow(WindowNative.GetWindowHandle(window)) / 96.0;

    internal static void SetInitialBounds(this Window window, int width, int height,
        (int Width, int Height)? landscape = null, bool center = true)
    {
        var app = window.AppWindow;
        var area = DisplayArea.GetFromWindowId(app.Id, DisplayAreaFallback.Primary).WorkArea;
        if (area.Width > area.Height && landscape is { } size) (width, height) = size;
        double scale = window.DpiScale();
        width = Math.Min((int)(width * scale), area.Width);
        height = Math.Min((int)(height * scale), area.Height);
        app.MoveAndResize(new RectInt32(area.X + (center ? (area.Width - width) / 2 : 0),
            area.Y + (center ? (area.Height - height) / 2 : 0), width, height));
    }
}
