using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Modem.App.Services;
using Modem.Core.Models;
using Windows.System;
namespace Modem.App;
public sealed partial class MainWindow
{
    private readonly CallRecordingService _callRecording = new();
    private (int Slot, int CallId)? _recordedCall;
    private (string Number, int Slot, DateTimeOffset? StartedAt)? _recordingContext;
    private bool _recordingBusy;
    private bool _recordingReady;
    private readonly HashSet<(int Slot, int CallId)> _recordingAttempts = [];
    private void UpdateCallRecordingState(CallSession? call)
    {
        _recordingReady = call?.IsActive == true;
        if (call is null) _recordingAttempts.Clear();
        CallRecordBtn.IsEnabled = !_recordingBusy && (_callRecording.IsRecording || _recordingReady);
        CallRecordBtn.IsChecked = _callRecording.IsRecording;
        CallRecordLabel.Text = _callRecording.IsRecording ? "停止录音" : "录音";
        if (_callRecording.IsRecording)
        {
            var duration = _callRecording.Duration;
            CallRecordingStatusText.Text = $"正在录音 · {(int)duration.TotalMinutes:D2}:{duration.Seconds:D2}";
            CallRecordingStatusText.Visibility = Visibility.Visible;
            if (call is null || !call.IsActive || _recordedCall != (call.Slot, call.CallId))
                StopCallRecording();
        }
        else if (_settings.AutoRecordCalls && call?.IsActive == true && _ctrl.CurrentState?.Audio.Ready == true && !_recordingBusy && _recordingAttempts.Add((call.Slot, call.CallId)))
        {
            _ = StartCallRecordingAsync(call, automatic: true);
        }
    }
    private async void OnToggleCallRecordingClick(object sender, RoutedEventArgs e)
    {
        if (_recordingBusy) return;
        if (_callRecording.IsRecording) { StopCallRecording(); return; }
        var call = _ctrl.ActiveCalls.FirstOrDefault(c => c.IsActive);
        if (call?.IsActive != true || !_recordingReady) { CallRecordBtn.IsChecked = false; return; }
        await StartCallRecordingAsync(call);
    }
    private async Task StartCallRecordingAsync(CallSession call, bool automatic = false)
    {
        if (_recordingBusy || _callRecording.IsRecording) return;
        _recordingAttempts.Add((call.Slot, call.CallId));
        _recordingBusy = true;
        CallRecordBtn.IsEnabled = false;
        CallRecordBtn.IsChecked = false;
        SetCallFeedback("");
        CallRecordingStatusText.Text = "正在开始录音";
        CallRecordingStatusText.Visibility = Visibility.Visible;
        try
        {
            _recordedCall = (call.Slot, call.CallId);
            _recordingContext = (call.Number, call.Slot, _ctrl.GetCallStartedTime(call.Slot, call.CallId));
            for (int attempt = 0; ; attempt++)
            {
                if (automatic && !CallStillActive())
                {
                    _recordedCall = null;
                    CallRecordingStatusText.Visibility = Visibility.Collapsed;
                    return;
                }
                try { await _callRecording.StartAsync(call.Number); break; }
                catch (IOException error) when (automatic && attempt < 19 && error.InnerException is Win32Exception { NativeErrorCode: 21 })
                {
                    await Task.Delay(150);
                }
            }
            if (!_ctrl.ActiveCalls.Any(c => c.IsActive && (c.Slot, c.CallId) == _recordedCall))
                await _callRecording.StopAsync();
        }
        catch (Exception error)
        {
            _recordedCall = null;
            CallRecordingStatusText.Visibility = Visibility.Collapsed;
            SetCallFeedback(automatic ? "自动录音未能开始：" + error.Message : error.Message);
        }
        finally { _recordingBusy = false; UpdateCallBanner(); }
        bool CallStillActive() => _ctrl.ActiveCalls.Any(c => c.IsActive && c.Slot == call.Slot && c.CallId == call.CallId);
    }
    private async void StopCallRecording()
    {
        if (_recordingBusy) return;
        _recordingBusy = true;
        CallRecordBtn.IsEnabled = false;
        CallRecordingStatusText.Text = "正在保存录音";
        try { await _callRecording.StopAsync(); }
        catch (Exception error) { SetCallFeedback("录音保存失败：" + error.Message); }
        finally { _recordedCall = null; _recordingBusy = false; UpdateCallBanner(); }
    }
    private void OnCallRecordingCompleted(CallRecordingResult result)
    {
        var context = _recordingContext;
        DispatcherQueue.TryEnqueue(() =>
        {
            if (result.Path is { } path && context is { StartedAt: { } startedAt })
            {
                try { _ctrl.Db.AddCallRecording(context.Value.Number, context.Value.Slot, startedAt, path); }
                catch (Microsoft.Data.Sqlite.SqliteException)
                {
                    result = result with { Error = result.Error ?? "录音已保存，通话关联未能保存" };
                }
            }
            RefreshPeerDetails();
            CallRecordBtn.IsChecked = false;
            CallRecordLabel.Text = "录音";
            CallRecordBtn.IsEnabled = !_recordingBusy && _recordingReady;
            CallRecordingStatusText.Text = result.Path is null ? "" : "录音已保存到“音乐 / 通信 / 通话录音”";
            CallRecordingStatusText.Visibility = result.Path is null ? Visibility.Collapsed : Visibility.Visible;
            if (result.Error is not null) SetCallFeedback(result.Error);
            CallRecordingNotice.Severity = result.Error is null ? InfoBarSeverity.Success : InfoBarSeverity.Warning;
            CallRecordingNotice.Title = result.Path is null ? "录音失败" : "录音已保存";
            CallRecordingNotice.Message = result.Error ?? System.IO.Path.GetFileName(result.Path);
            CallRecordingNotice.IsOpen = true;
        });
    }
    private async void OnOpenCallRecordingsClick(object sender, RoutedEventArgs e)
    {
        try
        {
            Directory.CreateDirectory(CallRecordingService.DirectoryPath);
            await Launcher.LaunchFolderPathAsync(CallRecordingService.DirectoryPath);
        }
        catch (Exception error) { SetCallFeedback("无法打开录音文件夹：" + error.Message); }
    }
}
