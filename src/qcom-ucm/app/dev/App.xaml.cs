using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;

namespace USB.App;

public partial class App : Application
{
    private MainWindow? window;

    public App() => InitializeComponent();

    protected override async void OnLaunched(LaunchActivatedEventArgs args)
    {
        var instance = AppInstance.FindOrRegisterForKey("UsbFunctionControl");
        if (!instance.IsCurrent)
        {
            await instance.RedirectActivationToAsync(AppInstance.GetCurrent().GetActivatedEventArgs());
            Exit();
            return;
        }
        window = new MainWindow();
        instance.Activated += (_, _) => window.DispatcherQueue.TryEnqueue(window.Activate);
        window.Activate();
    }
}
