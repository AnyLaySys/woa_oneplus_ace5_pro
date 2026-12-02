using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;
namespace Modem.App;
public sealed partial class MainWindow
{
    private static FrameworkElement? FindVisual(DependencyObject root, string name)
    {
        if (root is FrameworkElement element && element.Name == name) return element;
        for (int i = 0; i < VisualTreeHelper.GetChildrenCount(root); i++)
            if (FindVisual(VisualTreeHelper.GetChild(root, i), name) is { } found) return found;
        return null;
    }
    private async Task<ContentDialogResult> ShowDialogAsync(ContentDialog dialog)
    {
        dialog.XamlRoot = RootGrid.XamlRoot;
        dialog.RequestedTheme = RootGrid.RequestedTheme;
        FrameworkElement? surface = null;
        UIElement[] roots = [];
        void DismissOutside(object sender, PointerRoutedEventArgs e)
        {
            if (surface is null || !e.GetCurrentPoint(surface).Properties.IsLeftButtonPressed) return;
            var point = e.GetCurrentPoint(surface).Position;
            if (new Rect(0, 0, surface.ActualWidth, surface.ActualHeight).Contains(point)) return;
            e.Handled = true;
            dialog.Hide();
        }
        void Opened(ContentDialog sender, ContentDialogOpenedEventArgs e)
        {
            surface = FindVisual(dialog, "BackgroundElement");
            roots = VisualTreeHelper.GetOpenPopupsForXamlRoot(dialog.XamlRoot).Select(popup => popup.Child)
                .OfType<Microsoft.UI.Xaml.Shapes.Rectangle>().Cast<UIElement>().Append(dialog).ToArray();
            foreach (var root in roots)
                root.AddHandler(UIElement.PointerPressedEvent, new PointerEventHandler(DismissOutside), true);
        }
        dialog.Opened += Opened;
        try { return await dialog.ShowAsync(); }
        finally
        {
            dialog.Opened -= Opened;
            foreach (var root in roots)
                root.RemoveHandler(UIElement.PointerPressedEvent, new PointerEventHandler(DismissOutside));
        }
    }
}
