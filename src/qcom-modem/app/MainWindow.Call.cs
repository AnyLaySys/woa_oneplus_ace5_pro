using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;
using Modem.Core.Models;
namespace Modem.App;
public sealed partial class MainWindow
{
    private Storyboard? _callActionsAnimation;
    private string? _callUiState;
    private bool _callScreenShown;
    private bool _dialerOpenBeforeCall;
    private string _callDtmfDigits = "";
    private (string Number, string Name)? _callPeerIdentity;
    private CallSession? _displayedCall;
    private CallSession? DisplayedCall() => _displayedCall is { } shown
        ? _ctrl.ActiveCalls.FirstOrDefault(c => (c.Slot, c.CallId) == (shown.Slot, shown.CallId))
        : null;
    private void UpdateCallBanner()
    {
        var calls = _ctrl.ActiveCalls;
        var audio = _ctrl.CurrentState?.Audio;
        _callProximity.Update(audio is { Ready: true, Route: "earpiece" } &&
            calls.Any(call => call.State is "dialing" or "alerting" or "active" or "held"));
        CallMuteBtn.IsEnabled = CallSpeakerBtn.IsEnabled = audio?.Ready == true;
        CallMuteBtn.IsChecked = audio?.Mute == true;
        CallSpeakerBtn.IsChecked = audio?.Route == "speaker";
        if (calls.Count == 0)
        {
            _displayedCall = null;
            UpdateCallRecordingState(null);
            SetCallScreenVisible(false);
            CallDtmfNumberText.Text = "";
            SetCallFeedback("");
            _callPeerIdentity = null;
            _callUiState = null;
            _callClockTimer.Stop();
            return;
        }
        var c = calls[0];
        if (_displayedCall?.Slot != c.Slot || _displayedCall.CallId != c.CallId)
            _callDtmfDigits = "";
        _displayedCall = c;
        if (!_callClockTimer.IsEnabled) _callClockTimer.Start();
        var sim = _ctrl.GetSim(c.Slot);
        CallSimBadge.Background = (SolidColorBrush)Application.Current.Resources[c.Slot == 1 ? "Sim2BadgeBrush" : "Sim1BadgeBrush"];
        CallSimBadgeText.Text = sim is { Carrier.Length: > 0 } ? $"SIM {c.Slot + 1} · {sim.Carrier}" : $"SIM {c.Slot + 1}";
        CallModeText.Text = string.IsNullOrWhiteSpace(c.Mode) || c.Mode.Equals("Voice", StringComparison.OrdinalIgnoreCase) ? "语音通话" : c.Mode;
        string num = string.IsNullOrWhiteSpace(c.Number) ? "未知号码" : c.Number;
        string name = _ctrl.Db.ResolveDisplayName(num);
        CallPeerTitle.Text = name;
        CallPeerNumber.Text = name == num ? "" : num;
        CallPeerNumber.Visibility = name == num ? Visibility.Collapsed : Visibility.Visible;
        string region = GetCallRegion(num);
        CallPeerRegionText.Text = region;
        CallPeerRegionText.Visibility = region.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        if (_callPeerIdentity != (num, name))
        {
            _callPeerIdentity = (num, name);
            long contactId = _ctrl.Db.GetContactByNumber(num)?.Id ?? 0;
            CallPeerAvatar.Content = CreatePeerAvatar(num, name, contactId, 64);
        }
        SetCallScreenVisible(true);
        CallAnswerAction.Visibility = c.IsIncoming ? Visibility.Visible : Visibility.Collapsed;
        InCallControlsRow.Visibility = c.IsIncoming ? Visibility.Collapsed : Visibility.Visible;
        foreach (var key in DialPad.Children.OfType<Button>()) key.IsEnabled = c.IsActive;
        DialSmsBtn.Visibility = c.IsIncoming ? Visibility.Collapsed : Visibility.Visible;
        CallDtmfNumberText.Text = _callDtmfDigits;
        UpdateDialNumberRegion("");
        if (c.IsActive)
        {
            var connAt = _ctrl.GetCallConnectedTime(c.Slot, c.CallId);
            var span = connAt.HasValue ? DateTimeOffset.Now - connAt.Value : TimeSpan.Zero;
            CallStateSub.Text = $"通话中 · {(int)span.TotalMinutes:D2}:{span.Seconds:D2}";
        }
        else
        {
            CallStateSub.Text = c.State switch
            {
                "incoming" or "waiting" or "setup" or "pre_alerting" => "来电响铃中",
                "dialing" => "正在呼叫",
                "alerting" => "对方响铃中",
                "held" => "通话保持中",
                "disconnecting" => "正在挂断",
                _ => c.State,
            };
        }
        if (_callUiState != c.State)
        {
            _callUiState = c.State;
            AnimateEntrance(CallStateSub, y: 4);
        }
        UpdateCallRecordingState(calls.FirstOrDefault(call => call.IsActive) ?? c);
    }
    private void SetCallScreenVisible(bool visible)
    {
        if (_callScreenShown == visible) return;
        if (visible) ClosePeerDetails();
        _callScreenShown = visible;
        _callTouch = null;
        _swipeAxis = SwipeAxis.None;
        if (visible)
        {
            _dialerOpenBeforeCall = _dialerOpen;
            EndBatch();
            SelectTopTab(CallsTab);
            ApplyCallPage(false);
            _dialerOpen = true;
            DialStatus.Visibility = Visibility.Collapsed;
        }
        else
        {
            _dialerOpen = _dialerOpenBeforeCall;
            _callDtmfDigits = "";
            _dialNumberShown = !string.IsNullOrWhiteSpace(DialNumberBox.Text);
            UpdateDialNumberRegion(DialNumberBox.Text.Trim());
        }
        CrossFadePanels(visible ? CallHistoryContent : ActiveCallBanner, visible ? ActiveCallBanner : CallHistoryContent);
        CallRecordingNotice.Visibility = visible ? Visibility.Collapsed : Visibility.Visible;
        DialNumberBox.Visibility = visible ? Visibility.Collapsed : Visibility.Visible;
        CallDtmfNumberText.Visibility = visible ? Visibility.Visible : Visibility.Collapsed;
        DialSmsBtn.Visibility = Visibility.Visible;
        CallAnswerAction.Visibility = Visibility.Collapsed;
        foreach (var key in DialPad.Children.OfType<Button>()) key.IsEnabled = true;
        UpdateDialerLayout();
        AnimateCallActions(visible);
    }
    private void OnDialPadSizeChanged(object sender, SizeChangedEventArgs e)
    {
        double height = Math.Max(48, (e.NewSize.Height - DialPad.RowSpacing * 3) / 4);
        CallRecordBtn.Height = CallMuteBtn.Height = CallSpeakerBtn.Height = height;
    }
    private void AnimateCallActions(bool calling)
    {
        var brush = (SolidColorBrush)RootGrid.Resources["DialActionBrush"];
        var color = ((SolidColorBrush)Application.Current.Resources[calling ? "CallEndBrush" : "CallAcceptBrush"]).Color;
        var current = brush.Color;
        double dialOpacity = DialSimActions.Visibility == Visibility.Visible ? DialSimActions.Opacity : 0;
        double hangupOpacity = CallHangupBtn.Visibility == Visibility.Visible ? CallHangupBtn.Opacity : 0;
        _callActionsAnimation?.Stop();
        _callActionsAnimation = null;
        void Finish()
        {
            brush.Color = color;
            DialSimActions.Visibility = calling ? Visibility.Collapsed : Visibility.Visible;
            CallHangupBtn.Visibility = calling ? Visibility.Visible : Visibility.Collapsed;
            DialSimActions.Opacity = CallHangupBtn.Opacity = 1;
        }
        DialSimActions.IsHitTestVisible = !calling;
        CallHangupBtn.IsHitTestVisible = calling;
        if (!_uiSettings.AnimationsEnabled) { Finish(); return; }
        DialSimActions.Visibility = CallHangupBtn.Visibility = Visibility.Visible;
        var animation = new Storyboard();
        var fill = new ColorAnimation
        {
            From = current, To = color, Duration = new Duration(TimeSpan.FromMilliseconds(260)),
            EnableDependentAnimation = true,
            EasingFunction = new CubicEase { EasingMode = EasingMode.EaseInOut }
        };
        Storyboard.SetTarget(fill, brush);
        Storyboard.SetTargetProperty(fill, nameof(SolidColorBrush.Color));
        animation.Children.Add(fill);
        AddMotion(animation, DialSimActions, nameof(UIElement.Opacity), dialOpacity, calling ? 0 : 1, 220);
        AddMotion(animation, CallHangupBtn, nameof(UIElement.Opacity), hangupOpacity, calling ? 1 : 0, 220);
        _callActionsAnimation = animation;
        animation.Completed += (_, _) =>
        {
            if (_callActionsAnimation != animation) return;
            animation.Stop();
            _callActionsAnimation = null;
            Finish();
        };
        animation.Begin();
    }
    private async void OnAnswerCallClick(object sender, RoutedEventArgs e)
    {
        var c = DisplayedCall();
        if (c?.IsIncoming != true) return;
        CallAnswerBtn.IsEnabled = false;
        try { ShowCallResult(await _ctrl.AnswerAsync(c.Slot, c.CallId), "接听"); }
        finally { CallAnswerBtn.IsEnabled = true; }
    }
    private async void OnHangupCallClick(object sender, RoutedEventArgs e)
    {
        var c = DisplayedCall();
        if (c == null) return;
        CallHangupBtn.IsEnabled = false;
        try { ShowCallResult(await _ctrl.HangupAsync(c.Slot, c.CallId), "挂断"); }
        finally { CallHangupBtn.IsEnabled = true; }
    }
    private void ShowCallResult(PipeCommandResult result, string action)
    {
        SetCallFeedback(result.Ok ? "" : $"{action}失败：{CallErrorText(result.Error)}");
    }
    private static string CallErrorText(string? error) => error switch
    {
        "radio_off" => "蜂窝无线电已关闭，请在 Windows 设置中打开手机网络并关闭飞行模式",
        "no_network" => "未找到可用语音网络，请检查蜂窝信号与 IMS 注册状态",
        "slot_busy" => "主卡正在切换，请稍后重试",
        "data_switch_failed" => "无法确认数据订阅，主卡未更改",
        "call_busy" => "请在通话结束后切换主卡",
        "dial_failed" => "基带拒绝拨号，请检查蜂窝网络状态",
        "hangup_failed" => "基带拒绝挂断，已重新同步通话状态，请重试",
        "answer_failed" => "基带拒绝接听，请检查通话是否已结束",
        "dtmf_failed" => "按键音发送失败，请重试",
        "bad_dtmf" => "请输入有效的通话按键",
        "no_active_call" => "通话尚未接通或已经结束",
        _ => error ?? "未知错误",
    };
    private async void OnToggleMuteClick(object sender, RoutedEventArgs e)
    {
        bool muted = CallMuteBtn.IsChecked == true;
        var result = await _ctrl.SetAudioAsync(mute: muted);
        if (!result.Ok) { SetCallFeedback("静音设置失败，通话音频未连接"); UpdateCallBanner(); }
    }
    private async void OnToggleSpeakerClick(object sender, RoutedEventArgs e)
    {
        string route = CallSpeakerBtn.IsChecked == true ? "speaker" : "earpiece";
        var result = await _ctrl.SetAudioAsync(route: route);
        if (!result.Ok) { SetCallFeedback("音频切换失败，通话音频未连接"); UpdateCallBanner(); }
    }
    private async Task SendCallDtmfAsync(string digit)
    {
        var call = DisplayedCall();
        if (call?.IsActive != true) return;
        if (digit.Length == 1) PlayDialKeyTone(digit[0]);
        var result = await _ctrl.SendDtmfAsync(call.Slot, call.CallId, digit);
        ShowCallResult(result, "发送按键");
        if (result.Ok && _ctrl.ActiveCalls.Any(c => c.Slot == call.Slot && c.CallId == call.CallId && c.IsActive))
        {
            string digits = _callDtmfDigits + digit;
            _callDtmfDigits = digits.Length > 32 ? digits[^32..] : digits;
            CallDtmfNumberText.Text = _callDtmfDigits;
        }
    }
    private void SetCallFeedback(string message)
    {
        bool changed = CallFeedbackText.Text != message;
        CallFeedbackText.Text = message;
        CallFeedbackText.Visibility = message.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
        if (changed && message.Length > 0) AnimateEntrance(CallFeedbackText, y: 4);
    }
}
