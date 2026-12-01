using Modem.App.Services;
using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;

namespace Modem.App;

public partial class App : Application
{
    public static PhoneAppController Controller { get; private set; } = null!;
    public MainWindow? MainWindow { get; private set; }

    public App()
    {
        InitializeComponent();
    }

    protected override async void OnLaunched(Microsoft.UI.Xaml.LaunchActivatedEventArgs args)
    {
        try
        {
            var instance = AppInstance.FindOrRegisterForKey("Qcom.Phone");
            if (!instance.IsCurrent)
            {
                await instance.RedirectActivationToAsync(AppInstance.GetCurrent().GetActivatedEventArgs());
                Exit();
                return;
            }
            instance.Activated += (_, _) => MainWindow?.DispatcherQueue.TryEnqueue(() => MainWindow.RestoreWindow());
            Controller = new PhoneAppController();
            MainWindow = new MainWindow(Controller);
            MainWindow.Activate();
            Controller.Start();
        }
        catch
        {
            Exit();
        }
    }
}
