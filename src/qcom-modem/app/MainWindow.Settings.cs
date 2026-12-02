using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Modem.App.Services;
using Modem.Core.Models;
using Windows.Foundation;
namespace Modem.App;
public sealed partial class MainWindow
{
    private AppSettings _settings = new();
    private string SettingsPath => Path.Combine(Path.GetDirectoryName(_ctrl.Db.DbPath)!, "settings.json");
    private void InitializeAppSettings()
    {
        _settings = AppSettings.Load(SettingsPath);
        RootGrid.RequestedTheme = _settings.Theme;
        AppThemePicker.SelectedIndex = (int)_settings.Theme;
        AutoRecordingToggle.IsOn = _settings.AutoRecordCalls;
        DialKeyTonesToggle.IsOn = _settings.DialKeyTones;
    }
    private bool SaveAppSettings()
    {
        try
        {
            _settings.Save(SettingsPath);
            SettingsError.Visibility = Visibility.Collapsed;
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            SettingsError.Text = "设置无法保存，请重试";
            SettingsError.Visibility = Visibility.Visible;
            return false;
        }
    }
    private void OnAppThemeChanged(object sender, SelectionChangedEventArgs e)
    {
        var theme = (ElementTheme)AppThemePicker.SelectedIndex;
        if (!_layoutReady || !Enum.IsDefined(theme) || theme == _settings.Theme) return;
        var previous = _settings.Theme;
        _settings.Theme = theme;
        if (SaveAppSettings()) RootGrid.RequestedTheme = theme;
        else { _settings.Theme = previous; AppThemePicker.SelectedIndex = (int)previous; }
    }
    private void OnAutoRecordingChanged(object sender, RoutedEventArgs e)
    {
        if (!_layoutReady || AutoRecordingToggle.IsOn == _settings.AutoRecordCalls) return;
        bool previous = _settings.AutoRecordCalls;
        _settings.AutoRecordCalls = AutoRecordingToggle.IsOn;
        if (SaveAppSettings()) UpdateCallBanner();
        else { _settings.AutoRecordCalls = previous; AutoRecordingToggle.IsOn = previous; }
    }
    private void OnDialKeyTonesChanged(object sender, RoutedEventArgs e)
    {
        if (!_layoutReady || DialKeyTonesToggle.IsOn == _settings.DialKeyTones) return;
        bool previous = _settings.DialKeyTones;
        _settings.DialKeyTones = DialKeyTonesToggle.IsOn;
        if (!SaveAppSettings()) { _settings.DialKeyTones = previous; DialKeyTonesToggle.IsOn = previous; }
        if (!_settings.DialKeyTones) _dialKeyTonePlayer.Stop();
    }
    private async void OnSetDefaultSim1Click(object sender, RoutedEventArgs e) => await SetDefaultSimAsync(0);
    private async void OnSetDefaultSim2Click(object sender, RoutedEventArgs e) => await SetDefaultSimAsync(1);
    private async Task SetDefaultSimAsync(int slot)
    {
        var result = await _ctrl.SwitchSlotAsync(slot);
        SettingsError.Text = result.Ok ? "" : "设置默认卡失败：" + CallErrorText(result.Error);
        SettingsError.Visibility = result.Ok ? Visibility.Collapsed : Visibility.Visible;
        RefreshModemUi();
    }
    private void UpdateHeaderLayout()
    {
        if (RootGrid.ActualWidth <= 0) return;
        var sim1 = _ctrl.GetSim(0); var sim2 = _ctrl.GetSim(1);
        SetHeaderText(false);
        HeaderSimStatus.Measure(new Size(double.PositiveInfinity, 28));
        double available = Math.Max(0, RootGrid.ActualWidth - AppTitleBar.Padding.Left - AppTitleBar.Padding.Right - AppTitleIdentity.ActualWidth - AppTitleBar.ColumnSpacing);
        if (HeaderSimStatus.DesiredSize.Width > available) SetHeaderText(true);
        void SetHeaderText(bool compact)
        {
            Sim1HeaderBadge.Text = compact ? "1" : "SIM 1";
            Sim2HeaderBadge.Text = compact ? "2" : "SIM 2";
            Sim1StatusText.FontSize = Sim2StatusText.FontSize = compact ? 11 : 12;
            Sim1Signal.FontSize = Sim2Signal.FontSize = compact ? 16 : 18;
            Sim1StatusText.Text = Describe(sim1, compact);
            Sim2StatusText.Text = Describe(sim2, compact);
        }
        string Describe(SimSlotInfo? sim, bool compact)
        {
            if (!_ctrl.Modem.IsConnected) return compact ? "离线" : "未连接";
            if (sim?.Present != true) return compact ? "无卡" : "未插卡";
            if (!sim.Ready && !sim.Active) return "初始化";
            if (sim.Rat == "NoService") return "无服务";
            if (compact) return !sim.Active ? "待机" : string.IsNullOrWhiteSpace(sim.Rat) ? "就绪" : sim.Rat;
            string carrier = string.IsNullOrWhiteSpace(sim.Carrier) ? "就绪" : sim.Carrier;
            return sim.Active ? $"{carrier} {sim.Rat}".TrimEnd() : $"{carrier} 待机";
        }
    }
    private void PlayDialKeyTone(char key)
    {
        if (_settings.DialKeyTones) _dialKeyTonePlayer.Play(key);
    }
    private void UpdateTitleBarTheme()
    {
        bool dark = RootGrid.ActualTheme == ElementTheme.Dark;
        var titleBar = _appWindow.TitleBar;
        titleBar.ButtonBackgroundColor = titleBar.ButtonInactiveBackgroundColor = Colors.Transparent;
        titleBar.ButtonForegroundColor = dark ? Colors.White : Colors.Black;
        titleBar.ButtonInactiveForegroundColor = dark ? Colors.LightGray : Colors.Gray;
    }
}
