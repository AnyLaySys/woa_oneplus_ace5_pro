using System.Runtime.InteropServices;
using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;
using Microsoft.Windows.AppNotifications;

namespace Battery.App;

public partial class App : Application
{
    private MainWindow? window;

    public App() => InitializeComponent();

    protected override async void OnLaunched(LaunchActivatedEventArgs args)
    {
        var activation = AppInstance.GetCurrent().GetActivatedEventArgs();
        var instance = AppInstance.FindOrRegisterForKey("WoABattery");
        if (!instance.IsCurrent)
        {
            await instance.RedirectActivationToAsync(activation);
            Exit();
            return;
        }

        window = new MainWindow();
        instance.Activated += (_, redirected) =>
        {
            if (redirected.Data is AppNotificationActivatedEventArgs toast) DispatchNotification(toast);
            else window.DispatcherQueue.TryEnqueue(window.OpenWindow);
        };
        var manager = AppNotificationManager.Default;
        AppNotificationManager? notifications = null;
        manager.NotificationInvoked += OnNotificationInvoked;
        try
        {
            manager.Register("充电", new Uri(Path.Combine(AppContext.BaseDirectory, "Assets", "AppIcon.png")));
            notifications = manager;
        }
        catch (COMException) { manager.NotificationInvoked -= OnNotificationInvoked; }
        window.Closed += (_, _) =>
        {
            if (notifications is null) return;
            notifications.NotificationInvoked -= OnNotificationInvoked;
            notifications.Unregister();
        };
        window.Start(notifications);
        if (activation.Data is AppNotificationActivatedEventArgs toast) DispatchNotification(toast);
        else if (activation.Kind != ExtendedActivationKind.AppNotification &&
                 !Environment.GetCommandLineArgs().Contains("--background")) window.OpenWindow();
    }

    private void OnNotificationInvoked(AppNotificationManager sender, AppNotificationActivatedEventArgs args) => DispatchNotification(args);

    private void DispatchNotification(AppNotificationActivatedEventArgs args) =>
        window?.DispatcherQueue.TryEnqueue(() => window.ActivateNotification(args));
}
