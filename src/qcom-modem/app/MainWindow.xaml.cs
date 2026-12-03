using System.Collections.ObjectModel;
using System.Runtime.InteropServices;
using Modem.App.Services;
using Modem.Core.Models;
using Modem.Core.Sms;
using Modem.Core.Storage;
using Microsoft.UI;
using Microsoft.UI.Input;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;
using Windows.ApplicationModel.DataTransfer;
using Windows.Foundation;
using Windows.Globalization.Collation;
using Windows.Graphics;
using Windows.System;
using Windows.UI.Core;
using Windows.UI.ViewManagement;
using WinRT.Interop;
namespace Modem.App;
public sealed partial class MainWindow : Window
{
    private const double DialerGap = 12;
    private const double ContactsSwipeDistance = 60;
    private readonly PhoneAppController _ctrl;
    private readonly AppWindow _appWindow;
    private readonly IntPtr _hwnd;
    private readonly TrayIconService _tray;
    private readonly DispatcherTimer _callClockTimer;
    private readonly CharacterGroupings _pinyin = new("zh-CN");
    private readonly UISettings _uiSettings = new();
    private readonly DialKeyTonePlayer _dialKeyTonePlayer = new();
    private readonly CallProximityService _callProximity;
    private bool _allowRealClose;
    private bool _layoutReady;
    private bool _compactCalls;
    private bool _dialerOpen = true;
    private bool _dialNumberShown;
    private bool _dialing;
    private double _dialerExtent;
    private CallTouch? _callTouch;
    private SwipeAxis _swipeAxis;
    private Storyboard? _dialerAnimation;
    private Storyboard? _dialNumberAnimation;
    private string? _selectedPeer;
    private string? _renderedMessagesPeer;
    private string _renderedMessagesQuery = "";
    private bool _renderedMessagesBlocked;
    private long _latestRenderedMessageId;
    private ObservableCollection<MessageItem> _messageItems = [];
    private DialHistorySearch? _dialHistory;
    private List<CallLogEntry>? _searchableCallHistory;
    private readonly Dictionary<string, string> _callRegions = new(StringComparer.Ordinal);
    public MainWindow(PhoneAppController ctrl)
    {
        _ctrl = ctrl;
        InitializeComponent();
        InitializeAppSettings();
        BuildDialPad();
        _callRecording.Completed += OnCallRecordingCompleted;
        RegisterCallTouch();
        RegisterConversationTouch();
        UpdateSmsComposer();
        Activated += OnSmsWindowActivated;
        bool numberHeld = false;
        DialNumberBox.AddHandler(UIElement.PointerPressedEvent, new PointerEventHandler((_, _) => numberHeld = false), true);
        DialNumberBox.ContextMenuOpening += (_, e) =>
        {
            if (!numberHeld) return;
            numberHeld = false;
            e.Handled = true;
        };
        AddLongPress(DialNumberBox, () =>
        {
            numberHeld = true;
            CopyNumber(DialNumberBox.Text);
        });
        AddLongPress(DialBackspaceBtn, () => { if (_callScreenShown) { _callDtmfDigits = ""; UpdateCallBanner(); } else DialNumberBox.Text = ""; });
        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        _hwnd = WindowNative.GetWindowHandle(this);
        _callProximity = new CallProximityService(DispatcherQueue);
        Closed += (_, _) => _callProximity.Dispose();
        var winId = Win32Interop.GetWindowIdFromWindow(_hwnd);
        _appWindow = AppWindow.GetFromWindowId(winId);
        _appWindow.SetIcon(System.IO.Path.Combine(AppContext.BaseDirectory, "Assets", "AppIcon.ico"));
        var work = DisplayArea.GetFromWindowId(winId, DisplayAreaFallback.Primary).WorkArea;
        double scale = GetDpiForWindow(_hwnd) / 96.0;
        _appWindow.MoveAndResize(new RectInt32(work.X, work.Y,
            Math.Min((int)(940 * scale), work.Width), Math.Min((int)(850 * scale), work.Height)));
        _appWindow.Closing += OnAppWindowClosing;
        RootGrid.ActualThemeChanged += (_, _) => UpdateTitleBarTheme();
        UpdateTitleBarTheme();
        _tray = new TrayIconService(_hwnd);
        _tray.OpenRequested += () => DispatcherQueue.TryEnqueue(RestoreWindow);
        _tray.ExitRequested += () => DispatcherQueue.TryEnqueue(ExitApplication);
        _callClockTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        _callClockTimer.Tick += (_, _) => UpdateCallBanner();
        _ctrl.StateUpdated += () => DispatcherQueue.TryEnqueue(RefreshModemUi);
        _ctrl.CallsUpdated += () => DispatcherQueue.TryEnqueue(UpdateCallBanner);
        _ctrl.MessagesUpdated += peer => DispatcherQueue.TryEnqueue(() => RefreshMessagesUi(peer));
        _ctrl.CallLogsUpdated += () => DispatcherQueue.TryEnqueue(RefreshCallLogsUi);
        _ctrl.BringToForegroundRequested += () => DispatcherQueue.TryEnqueue(RestoreWindow);
        _ctrl.NavigateToConversation += (peer, slot) => DispatcherQueue.TryEnqueue(() => OpenSmsWithPeer(peer, slot));
        RefreshModemUi();
        RefreshConversationsUi();
        RefreshCallLogsUi();
        RefreshContactsUi();
        UpdateCallBanner();
        _layoutReady = true;
        UpdateResponsiveLayout();
        UpdateDialerLayout();
    }
    private void OnRootSizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (_layoutReady) UpdateResponsiveLayout();
    }
    private void UpdateResponsiveLayout()
    {
        if (!_layoutReady) return;
        var display = DisplayArea.GetFromWindowId(_appWindow.Id, DisplayAreaFallback.Primary).OuterBounds;
        double scale = RootGrid.XamlRoot?.RasterizationScale ?? GetDpiForWindow(_hwnd) / 96.0;
        double portraitWidth = Math.Min(display.Width, display.Height) / scale;
        double compactWidth = Math.Max(600, Math.Min(portraitWidth, RootGrid.ActualHeight));
        bool compact = RootGrid.ActualWidth <= compactWidth;
        UpdateHeaderLayout();
        if (_compactCalls != compact)
        {
            _compactCalls = compact;
            PageCalls.ColumnDefinitions[1].Width = compact ? new GridLength(0) : GridLength.Auto;
            PageCalls.RowDefinitions[1].Height = compact ? GridLength.Auto : new GridLength(0);
            Grid.SetColumn(DialerHost, compact ? 0 : 1);
            Grid.SetRow(DialerHost, compact ? 1 : 0);
            UpdateDialerLayout();
        }
        UpdateSmsPaneLayout();
        UpdatePeerDetailsLayout();
    }
    private void UpdateSmsPaneLayout()
    {
        bool compact = _compactCalls;
        SmsListColumn.Width = compact ? new GridLength(1, GridUnitType.Star)
            : new GridLength(Math.Clamp(RootGrid.ActualWidth * 0.42, 310, 400));
        PageSms.ColumnDefinitions[1].Width = compact ? new GridLength(0) : new GridLength(1, GridUnitType.Star);
        PageSms.ColumnSpacing = compact ? 0 : 14;
        Grid.SetColumn(SmsThreadPane, compact ? 0 : 1);
        Grid.SetRow(SmsThreadPane, compact && _composingSms ? 1 : 0);
        PageSms.RowDefinitions[1].Height = compact && _composingSms ? GridLength.Auto : new GridLength(0);
        PageSms.RowSpacing = compact && _composingSms ? 10 : 0;
        SmsListPane.Visibility = compact && !_composingSms && _selectedPeer != null ? Visibility.Collapsed : Visibility.Visible;
        SmsThreadPane.Visibility = _selectedPeer is null && !_composingSms ? Visibility.Collapsed : Visibility.Visible;
        SmsBackBtn.Visibility = compact || _composingSms ? Visibility.Visible : Visibility.Collapsed;
    }
    private void OnSmsBackClick(object sender, RoutedEventArgs e)
    {
        if (_sendingSms) return;
        if (_composingSms) EndSmsComposition();
        ShowConversationList();
    }
    private void ShowConversationList()
    {
        _smsViewVersion++;
        _selectedPeer = null;
        UpdateSmsPaneLayout();
        AnimateEntrance(SmsListPane, x: -28, y: 0);
    }
    private void ClearMessagesView()
    {
        _renderedMessagesPeer = null;
        _renderedMessagesQuery = "";
        _latestRenderedMessageId = 0;
        _messageItems.Clear();
        MessagesList.ItemsSource = null;
    }
    private void CloseSmsThread()
    {
        SmsInputBox.Text = "";
        ClearMessagesView();
        ShowConversationList();
    }
    private void OnAppWindowClosing(AppWindow sender, AppWindowClosingEventArgs args)
    {
        if (!_allowRealClose)
        {
            args.Cancel = true;
            _appWindow.Hide();
        }
    }
    public void RestoreWindow()
    {
        _appWindow.Show();
        SetForegroundWindow(_hwnd);
        Activate();
    }
    private async void ExitApplication()
    {
        _allowRealClose = true;
        _callClockTimer.Stop();
        _callProximity.Dispose();
        CancelConversationPress();
        StopPeerRecording();
        _peerPlayback?.Dispose();
        _dialKeyTonePlayer.Dispose();
        _tray.Dispose();
        await _callRecording.StopAsync();
        await _ctrl.DisposeAsync();
        Close();
    }
    private void OnTopTabClick(object sender, RoutedEventArgs e) => SelectTopTab((ToggleButton)sender);
    private void SelectTopTab(ToggleButton tab, bool resumeConversation = true)
    {
        if (tab != CallsTab)
        {
            ClosePeerDetails();
            CloseContactEditor();
        }
        bool switched = tab == CallsTab
            ? PageSms.Visibility == Visibility.Visible || PageSettings.Visibility == Visibility.Visible
            : (tab == MessagesTab ? PageSms.Visibility : PageSettings.Visibility) != Visibility.Visible;
        CallsTab.IsChecked = tab == CallsTab;
        MessagesTab.IsChecked = tab == MessagesTab;
        SettingsTab.IsChecked = tab == SettingsTab;
        PageSms.Visibility = tab == MessagesTab ? Visibility.Visible : Visibility.Collapsed;
        PageSettings.Visibility = tab == SettingsTab ? Visibility.Visible : Visibility.Collapsed;
        if (switched)
        {
            EndBatch();
            _callTouch = null;
            _swipeAxis = SwipeAxis.None;
            ApplyCallPage(false);
            AnimateEntrance(PageViewport);
        }
        else if (tab == CallsTab)
        {
            SettleCallPage(false);
        }
        if (tab == CallsTab)
        {
            if (!_blockedCalls) _ctrl.Db.MarkMissedCallsRead();
            RefreshCallLogsUi();
        }
        else if (tab == MessagesTab && resumeConversation)
        {
            if (switched) RefreshVisibleSmsThread();
            RefreshConversationsUi();
        }
    }
    private void OpenSmsWithPeer(string peer, int slot, bool navigate = true, bool blocked = false,
        string? knownName = null, ConversationItem? conversationItem = null)
    {
        EndBatch();
        EndSmsComposition();
        SetSmsInterception(blocked);
        int version = ++_smsViewVersion;
        SmsInputBox.Text = "";
        SmsComposerFeedback.Visibility = Visibility.Collapsed;
        if (navigate && MessagesTab.IsChecked != true) SelectTopTab(MessagesTab, resumeConversation: false);
        _selectedPeer = peer;
        UpdateSmsThreadHeader(knownName);
        _smsSlot = Math.Clamp(slot, 0, 1);
        UpdateSmsComposer();
        bool hadUnread = conversationItem is null || conversationItem.Conversation.UnreadCount > 0;
        conversationItem?.ClearUnread();
        _ = OpenSmsMessagesAsync(peer, _blockedSms, version, hadUnread, refreshList: conversationItem is null);
    }
    private async Task OpenSmsMessagesAsync(string peer, bool blocked, int version, bool markRead, bool refreshList)
    {
        List<SmsMessageRecord> msgs = string.IsNullOrWhiteSpace(peer)
            ? []
            : await Task.Run(() => _ctrl.Db.GetMessages(peer, blocked: blocked));
        if (version != _smsViewVersion) return;
        UpdateSmsPaneLayout();
        ApplyMessages(peer, blocked, msgs, animateNew: false);
        AnimateEntrance(SmsThreadPane, x: _compactCalls ? 28 : 0, y: _compactCalls ? 0 : 8);
        if (!markRead || string.IsNullOrWhiteSpace(peer)) return;
        int unread = await Task.Run(() =>
        {
            _ctrl.Db.MarkConversationRead(peer, blocked);
            return _ctrl.Db.GetUnreadCount();
        });
        UpdateTabBadge(MessagesBadge, MessagesBadgeText, unread);
        if (refreshList) RefreshConversationsUi();
    }
    private void RefreshModemUi()
    {
        bool conn = _ctrl.Modem.IsConnected;
        var st = conn ? _ctrl.CurrentState : null;
        var sim1 = st?.Sims.FirstOrDefault(s => s.Slot == 0);
        var sim2 = st?.Sims.FirstOrDefault(s => s.Slot == 1);
        UpdateSimStatus(sim1, conn, Sim1Status, Sim1StatusText, Sim1Signal, DialSim1Btn, Sim1CardCarrier, Sim1CardDetails, 0);
        UpdateSimStatus(sim2, conn, Sim2Status, Sim2StatusText, Sim2Signal, DialSim2Btn, Sim2CardCarrier, Sim2CardDetails, 1);
        bool canSwitch = conn && sim1 is { Present: true, Ready: true } && sim2 is { Present: true, Ready: true };
        DefaultSim1Button.IsEnabled = canSwitch && sim1!.Active == false;
        DefaultSim2Button.IsEnabled = canSwitch && sim2!.Active == false;
        UpdateHeaderLayout();
        UpdateSmsComposer();
        string tip = sim1 is { Present: true }
            ? $"通信 · {sim1.Carrier} {sim1.Rat} ({sim1.SignalPct}%)"
            : "通信";
        _tray.UpdateTooltip(tip);
    }
    private void UpdateSimStatus(
        SimSlotInfo? sim, bool connected, Border status, TextBlock pillText, FontIcon signal, Button dialBtn,
        TextBlock cardCarrier, TextBlock cardDetails, int slotIdx)
    {
        bool present = connected && sim?.Present == true;
        string carrier = string.IsNullOrWhiteSpace(sim?.Carrier) ? "就绪" : sim.Carrier;
        string rat = sim?.Rat == "NoService" ? "无服务" : sim?.Rat ?? "";
        pillText.Text = !connected ? "未连接" : !present ? "未插卡" : !sim!.Ready && !sim.Active ? "初始化"
            : sim.Active ? $"{carrier} {rat}".TrimEnd() : $"{carrier} 待机";
        signal.Visibility = present && (sim!.Ready || sim.Active) ? Visibility.Visible : Visibility.Collapsed;
        signal.Glyph = !present ? "\uE871" : !sim!.Ready && !sim.Active ? "\uE895" : !sim.Active ? "\uE73E"
            : char.ConvertFromUtf32(sim.SignalPct <= 0 || sim.Rat == "NoService" ? 0xE871 : 0xE86C + Math.Clamp((sim.SignalPct - 1) / 20, 0, 4));
        string details = !connected ? "未连接" : !present ? "未插卡"
            : $"{carrier} · {(sim!.Active ? "默认卡" : "备用卡")} · {rat} · 信号 {sim.SignalPct}% · IMS {(sim.IsImsRegistered ? "已注册" : "未注册")}";
        ToolTipService.SetToolTip(status, $"SIM {slotIdx + 1} · {details}");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(status, $"SIM {slotIdx + 1} · {details}");
        dialBtn.IsEnabled = present && (sim!.Ready || sim.Active);
        ToolTipService.SetToolTip(dialBtn, details);
        cardCarrier.Text = !connected ? "未连接" : !present ? "未插卡" : carrier;
        cardDetails.Text = !connected ? "" : !present ? "插入 SIM 卡后即可使用"
            : $"{(sim!.Active ? "默认卡" : "备用卡")} · {(sim.Ready ? "已就绪" : "初始化中")}\n" +
              $"{rat} · {sim.SignalPct}%\nIMS {(sim.IsImsRegistered ? "已注册" : "未注册")}";
    }
    private void OnCallPageSizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (_layoutReady) UpdateDialerLayout();
    }
    private void UpdateDialerLayout()
    {
        _dialerAnimation?.Stop();
        _dialerAnimation = null;
        _dialNumberAnimation?.Stop();
        _dialNumberAnimation = null;
        bool numberShown = _callScreenShown || _dialNumberShown;
        DialNumberPanel.Height = numberShown ? DialNumberContent.Height : 0;
        DialNumberPanel.Visibility = numberShown ? Visibility.Visible : Visibility.Collapsed;
        DialNumberContent.Opacity = 1;
        double pane = GetDialerPaneHeight(numberShown);
        _dialerExtent = pane > 0 ? pane + DialerGap : 0;
        DialerPane.Width = _compactCalls ? double.NaN : pane;
        DialerPane.Height = _compactCalls ? pane : double.NaN;
        DialerPane.HorizontalAlignment = _compactCalls ? HorizontalAlignment.Stretch : HorizontalAlignment.Left;
        DialerPane.VerticalAlignment = _compactCalls ? VerticalAlignment.Top : VerticalAlignment.Stretch;
        DialerPane.Margin = _compactCalls ? new Thickness(0, DialerGap, 0, 0) : new Thickness(DialerGap, 0, 0, 0);
        ApplyDialerState();
        UpdatePeerDetailsLayout();
    }
    private double GetDialerPaneHeight(bool numberShown)
    {
        double dimension = _compactCalls ? PageCalls.ActualHeight : PageCalls.ActualWidth;
        double pane = Math.Max(0, (dimension - DialerGap) / 2);
        return Math.Max(0, pane - (_compactCalls && !numberShown ? DialNumberContent.Height : 0));
    }
    private void ApplyDialerState()
    {
        double extent = _dialerOpen ? _dialerExtent : 0;
        DialerHost.Width = _compactCalls ? double.NaN : extent;
        DialerHost.Height = _compactCalls ? extent : double.NaN;
        DialerHost.Visibility = _dialerOpen ? Visibility.Visible : Visibility.Collapsed;
        DialerHost.IsHitTestVisible = _dialerOpen;
        DialerSlide.Y = 0;
        DialerPane.Opacity = 1;
        UpdateDialerBottomEdge();
        CallLogsList.Padding = new Thickness(8, 8, 8, _dialerOpen ? 8 : 8 + DialerBottomEdge.Height);
    }
    private void UpdateDialerBottomEdge() =>
        DialerBottomEdge.Visibility = !_dialerOpen && !_callPageMoving && _dialerAnimation is null && PageCalls.Visibility == Visibility.Visible
            ? Visibility.Visible : Visibility.Collapsed;
    private void SetDialerOpen(bool open)
    {
        if (_dialerOpen == open || _callScreenShown) return;
        double current = _compactCalls ? DialerHost.ActualHeight : DialerHost.ActualWidth;
        double slide = _dialerAnimation is not null ? DialerSlide.Y : open ? 30 : 0;
        double opacity = _dialerAnimation is not null ? DialerPane.Opacity : open ? 0.35 : 1;
        _dialerOpen = open;
        _dialerAnimation?.Stop();
        _dialerAnimation = null;
        if (!_uiSettings.AnimationsEnabled || _dialerExtent == 0)
        {
            ApplyDialerState();
            return;
        }
        DialerBottomEdge.Visibility = Visibility.Collapsed;
        DialerHost.Visibility = Visibility.Visible;
        DialerHost.IsHitTestVisible = false;
        var animation = new Storyboard();
        AddMotion(animation, DialerHost, _compactCalls ? "Height" : "Width", current, open ? _dialerExtent : 0, 240, layout: true);
        AddMotion(animation, DialerSlide, nameof(TranslateTransform.Y), slide, open ? 0 : 30, 240);
        AddMotion(animation, DialerPane, nameof(UIElement.Opacity), opacity, open ? 1 : 0, 200);
        _dialerAnimation = animation;
        animation.Completed += (_, _) =>
        {
            if (_dialerAnimation != animation) return;
            _dialerAnimation = null;
            ApplyDialerState();
            animation.Stop();
        };
        animation.Begin();
    }
    private void OnDialerHostSizeChanged(object sender, SizeChangedEventArgs e) =>
        DialerClip.Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height);
    private enum CallTouchArea { Dialer, BottomEdge, History, Contacts }
    private enum SwipeAxis { None, Horizontal, Vertical }
    private sealed record CallTouch(uint PointerId, Point Origin, UIElement Source,
        CallTouchArea Area, ScrollViewer? Scroll, double ScrollOffset, Border? Row);
    private void RegisterCallTouch()
    {
        var pressed = new PointerEventHandler(OnCallTouchPressed);
        DialerHost.AddHandler(UIElement.PointerPressedEvent, pressed, true);
        DialerBottomEdge.AddHandler(UIElement.PointerPressedEvent, pressed, true);
        PageCalls.AddHandler(UIElement.PointerPressedEvent, pressed, true);
        PageContacts.AddHandler(UIElement.PointerPressedEvent, pressed, true);
        RootGrid.AddHandler(UIElement.PointerMovedEvent, new PointerEventHandler(OnCallTouchMoved), true);
        RootGrid.AddHandler(UIElement.PointerReleasedEvent, new PointerEventHandler(OnCallTouchReleased), true);
        RootGrid.AddHandler(UIElement.PointerCanceledEvent, new PointerEventHandler(OnCallTouchEnded), true);
        RootGrid.AddHandler(UIElement.PointerCaptureLostEvent, new PointerEventHandler(OnCallTouchCaptureLost), true);
        RootGrid.AddHandler(UIElement.HoldingEvent, new HoldingEventHandler(OnCallRowHolding), true);
    }
    private void OnCallTouchPressed(object sender, PointerRoutedEventArgs e)
    {
        if (_callScreenShown || e.Pointer.PointerDeviceType != PointerDeviceType.Touch || _callTouch is not null) return;
        var area = ReferenceEquals(sender, DialerHost) ? CallTouchArea.Dialer
            : ReferenceEquals(sender, DialerBottomEdge) ? CallTouchArea.BottomEdge
            : ReferenceEquals(sender, PageContacts) ? CallTouchArea.Contacts : CallTouchArea.History;
        var source = e.OriginalSource as UIElement ?? (UIElement)sender;
        if (IsInsidePeerDetails(source)) return;
        if ((area is CallTouchArea.History or CallTouchArea.Contacts) && IsTextInput(source)) return;
        var scroll = area == CallTouchArea.Dialer ? DialerPane : FindCallScrollViewer(source);
        if (area == CallTouchArea.BottomEdge && !RootGrid.CapturePointer(e.Pointer)) return;
        bool captured = (area is CallTouchArea.History or CallTouchArea.Contacts) &&
            !IsCallRowButton(source) && FindCallPointerCapture(source, e.Pointer) is null && RootGrid.CapturePointer(e.Pointer);
        var row = captured ? FindCallRow(source) : null;
        _callTouch = new CallTouch(e.Pointer.PointerId, e.GetCurrentPoint(RootGrid).Position,
            source, area, scroll, scroll?.VerticalOffset ?? 0, row);
        _swipeAxis = SwipeAxis.None;
        if (area == CallTouchArea.Dialer) source.CancelDirectManipulations();
    }
    private static bool IsTextInput(UIElement source)
    {
        for (DependencyObject? element = source; element is not null; element = VisualTreeHelper.GetParent(element))
            if (element is TextBox) return true;
        return false;
    }
    private static bool IsCallRowButton(UIElement source)
    {
        for (DependencyObject? element = source; element is not null && element is not ListViewItem;
             element = VisualTreeHelper.GetParent(element))
        {
            if (element is ButtonBase) return true;
        }
        return false;
    }
    private static Border? FindCallRow(UIElement source)
    {
        for (DependencyObject? element = source; element is not null && element is not ListViewItem;
             element = VisualTreeHelper.GetParent(element))
        {
            if (element is Border { Tag: CallLogEntry or ContactEntry } row) return row;
        }
        return null;
    }
    private ScrollViewer? FindCallScrollViewer(UIElement source)
    {
        for (DependencyObject? element = source; element is not null && element != RootGrid;
             element = VisualTreeHelper.GetParent(element))
        {
            if (element is ScrollViewer scroll) return scroll;
        }
        return null;
    }
    private void OnCallTouchMoved(object sender, PointerRoutedEventArgs e)
    {
        if (_callTouch is not { } touch || touch.PointerId != e.Pointer.PointerId) return;
        Point position = e.GetCurrentPoint(RootGrid).Position;
        double x = position.X - touch.Origin.X;
        double y = position.Y - touch.Origin.Y;
        bool reveal = touch.Area == CallTouchArea.BottomEdge;
        if (_swipeAxis == SwipeAxis.None)
        {
            double horizontal = touch.Area == CallTouchArea.Contacts ? x : -x;
            if (!reveal && horizontal >= 12 && horizontal > Math.Abs(y))
                _swipeAxis = SwipeAxis.Horizontal;
            else if (Math.Abs(y) >= 12 && Math.Abs(y) > Math.Abs(x))
                _swipeAxis = SwipeAxis.Vertical;
            else
                return;
            if (!reveal && !CaptureCallDrag(touch, e.Pointer))
            {
                OnCallTouchEnded(sender, e);
                return;
            }
        }
        e.Handled = true;
        if (_swipeAxis == SwipeAxis.Horizontal)
        {
            MoveCallPageWithTouch(touch.Area == CallTouchArea.Contacts, x);
        }
        else if ((reveal && y <= -36) || (touch.Area == CallTouchArea.Dialer && y >= 44))
        {
            OnCallTouchEnded(sender, e);
            SetDialerOpen(reveal);
        }
        else if (touch.Scroll is { ScrollableHeight: > 0 } scroll)
        {
            double offset = Math.Clamp(touch.ScrollOffset - y, 0, scroll.ScrollableHeight);
            scroll.ChangeView(null, offset, null, true);
        }
    }
    private bool CaptureCallDrag(CallTouch touch, Pointer pointer)
    {
        if (HasCallPointerCapture(RootGrid, pointer)) return true;
        FindCallPointerCapture(touch.Source, pointer)?.ReleasePointerCapture(pointer);
        return RootGrid.CapturePointer(pointer);
    }
    private UIElement? FindCallPointerCapture(UIElement source, Pointer pointer)
    {
        for (DependencyObject? element = source; element is not null && element != RootGrid;
             element = VisualTreeHelper.GetParent(element))
        {
            if (element is UIElement control && HasCallPointerCapture(control, pointer))
                return control;
        }
        return null;
    }
    private static bool HasCallPointerCapture(UIElement control, Pointer pointer) =>
        control.PointerCaptures?.Any(p => p.PointerId == pointer.PointerId) == true;
    private async void OnCallTouchReleased(object sender, PointerRoutedEventArgs e)
    {
        if (_swipeAxis == SwipeAxis.Horizontal && _callTouch is { } swipe && swipe.PointerId == e.Pointer.PointerId)
        {
            bool fromContacts = swipe.Area == CallTouchArea.Contacts;
            double distance = e.GetCurrentPoint(RootGrid).Position.X - swipe.Origin.X;
            _callTouch = null;
            _swipeAxis = SwipeAxis.None;
            SettleCallPage((fromContacts ? distance : -distance) >= ContactsSwipeDistance ? !fromContacts : fromContacts);
            e.Handled = true;
            return;
        }
        if (_swipeAxis == SwipeAxis.None && _callTouch is { Row: { } row } touch &&
            touch.PointerId == e.Pointer.PointerId)
        {
            var position = e.GetCurrentPoint(RootGrid).Position;
            if (Math.Abs(position.X - touch.Origin.X) < 12 && Math.Abs(position.Y - touch.Origin.Y) < 12)
            {
                var list = touch.Area == CallTouchArea.History ? CallLogsList : ContactsList;
                object item = row.DataContext is RecordItem record ? record : row;
                e.Handled = true;
                OnCallTouchEnded(sender, e);
                await ActivateCallRecordAsync(list, item);
                return;
            }
        }
        OnCallTouchEnded(sender, e);
    }
    private void OnCallRowHolding(object sender, HoldingRoutedEventArgs e)
    {
        if (_batchList is not null || _swipeAxis != SwipeAxis.None || e.HoldingState != HoldingState.Started ||
            _callTouch?.Row is not { } row) return;
        _callTouch = null;
        e.Handled = true;
        ShowRecordMenu(row, row.Tag, e.GetPosition(row));
    }
    private void OnCallTouchEnded(object sender, PointerRoutedEventArgs e)
    {
        if (_callTouch?.PointerId != e.Pointer.PointerId) return;
        bool horizontal = _swipeAxis == SwipeAxis.Horizontal;
        _callTouch = null;
        _swipeAxis = SwipeAxis.None;
        if (horizontal) SettleCallPage(_contactsShown);
    }
    private void OnCallTouchCaptureLost(object sender, PointerRoutedEventArgs e)
    {
        if (ReferenceEquals(e.OriginalSource, RootGrid) ||
            (_swipeAxis == SwipeAxis.None && !HasCallPointerCapture(RootGrid, e.Pointer))) OnCallTouchEnded(sender, e);
    }
    private void OnDialNumberPanelSizeChanged(object sender, SizeChangedEventArgs e) =>
        DialNumberClip.Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height);
    private void SetDialNumberShown(bool shown)
    {
        if (_callScreenShown)
        {
            _dialNumberShown = shown;
            return;
        }
        if (_dialNumberShown == shown) return;
        _dialNumberShown = shown;
        double current = DialNumberPanel.ActualHeight;
        double height = shown ? DialNumberContent.Height : 0;
        double currentExtent = _compactCalls ? DialerHost.ActualHeight : DialerHost.ActualWidth;
        double pane = GetDialerPaneHeight(shown);
        _dialerExtent = pane > 0 ? pane + DialerGap : 0;
        if (_compactCalls) DialerPane.Height = pane;
        double opacity = DialNumberPanel.Visibility == Visibility.Visible ? DialNumberContent.Opacity : 0;
        _dialNumberAnimation?.Stop();
        _dialNumberAnimation = null;
        if (!_uiSettings.AnimationsEnabled || !_dialerOpen)
        {
            DialNumberPanel.Height = height;
            DialNumberPanel.Visibility = shown ? Visibility.Visible : Visibility.Collapsed;
            ApplyDialerState();
            return;
        }
        DialNumberPanel.Visibility = Visibility.Visible;
        var animation = new Storyboard();
        AddMotion(animation, DialNumberPanel, nameof(FrameworkElement.Height), current, height, 180, layout: true);
        AddMotion(animation, DialNumberContent, nameof(UIElement.Opacity), opacity, shown ? 1 : 0, 150);
        if (_compactCalls && _dialerAnimation is null)
            AddMotion(animation, DialerHost, "Height", currentExtent, _dialerExtent, 180, layout: true);
        _dialNumberAnimation = animation;
        animation.Completed += (_, _) =>
        {
            if (_dialNumberAnimation != animation) return;
            animation.Stop();
            _dialNumberAnimation = null;
            DialNumberPanel.Height = height;
            DialNumberPanel.Visibility = shown ? Visibility.Visible : Visibility.Collapsed;
            if (_compactCalls && _dialerAnimation is null) DialerHost.Height = _dialerOpen ? _dialerExtent : 0;
        };
        animation.Begin();
    }
    private void OnDialerSizeChanged(object sender, SizeChangedEventArgs e)
    {
        var padding = DialerPane.Padding;
        var border = DialerPane.BorderThickness;
        DialerContent.MinHeight = Math.Max(0, e.NewSize.Height - padding.Top - padding.Bottom - border.Top - border.Bottom);
    }
    private void BuildDialPad()
    {
        const string keys = "123456789*0#";
        for (int i = 0; i < keys.Length; i++)
        {
            char digit = keys[i];
            string letters = digit == '0' ? "+" : DialHistorySearch.LettersFor(digit);
            var label = new StackPanel { HorizontalAlignment = HorizontalAlignment.Center };
            label.Children.Add(new TextBlock
            {
                Text = digit.ToString(), FontSize = 28, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
                TextAlignment = TextAlignment.Center
            });
            if (letters.Length != 0)
            {
                label.Children.Add(new TextBlock
                {
                    Text = letters, Style = (Style)DialPad.Resources["DialPadLetterStyle"]
                });
            }
            var key = new Button { Content = label, Style = (Style)DialPad.Resources["DialPadKeyStyle"] };
            Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(key, digit.ToString());
            if (digit == '0')
            {
                bool held = false;
                key.AddHandler(UIElement.PointerPressedEvent, new PointerEventHandler((_, _) => held = false), true);
                key.AddHandler(UIElement.PointerReleasedEvent, new PointerEventHandler((_, _) =>
                    DispatcherQueue.TryEnqueue(() => held = false)), true);
                key.Click += (_, _) => { if (!held) EditDialNumber("0"); };
                AddLongPress(key, () =>
                {
                    held = true;
                    EditDialNumber("+");
                });
                ToolTipService.SetToolTip(key, "长按或右键输入 +");
                key.RightTapped += (_, e) =>
                {
                    if (e.PointerDeviceType != PointerDeviceType.Mouse) return;
                    EditDialNumber("+");
                    e.Handled = true;
                };
            }
            else key.Click += (_, _) => EditDialNumber(digit.ToString());
            Grid.SetRow(key, i / 3);
            Grid.SetColumn(key, i % 3);
            DialPad.Children.Add(key);
        }
    }
    private static void AddLongPress(UIElement element, Action action)
    {
        element.AddHandler(UIElement.HoldingEvent, new HoldingEventHandler((_, e) =>
        {
            if (e.HoldingState != HoldingState.Started) return;
            action();
            e.Handled = true;
        }), true);
    }
    private void CopyNumber(string number)
    {
        if (string.IsNullOrWhiteSpace(number)) return;
        var data = new DataPackage();
        data.SetText(number);
        Clipboard.SetContent(data);
        SetDialStatus("已复制号码");
    }
    private async void EditDialNumber(string value)
    {
        if (_callScreenShown)
        {
            if (value.Length == 1 && value[0] is >= '0' and <= '9' or '*' or '#')
                await SendCallDtmfAsync(value);
            else if (value.Length == 0 && _callDtmfDigits.Length > 0)
            {
                _callDtmfDigits = _callDtmfDigits[..^1];
                UpdateCallBanner();
            }
            return;
        }
        if (value.Length == 1) PlayDialKeyTone(value[0]);
        string number = DialNumberBox.Text;
        int start = DialNumberBox.SelectionStart;
        int end = start + DialNumberBox.SelectionLength;
        if (value.Length == 0 && start == end && start > 0) start--;
        DialNumberBox.Text = number[..start] + value + number[end..];
        DialNumberBox.Select(start + value.Length, 0);
    }
    private bool CanHandleDialKeys() => !_callScreenShown && _peerDetailsNumber is null && PageCalls.Visibility == Visibility.Visible && !_callPageMoving &&
        RootGrid.XamlRoot is { } root && FocusManager.GetFocusedElement(root) is not TextBox;
    private async void OnDialCharacterReceived(UIElement sender, CharacterReceivedRoutedEventArgs e)
    {
        if (_callScreenShown && PageCalls.Visibility == Visibility.Visible)
        {
            if (e.Character is >= '0' and <= '9' or '*' or '#')
                await SendCallDtmfAsync(e.Character.ToString());
            e.Handled = true;
            return;
        }
        if (!CanHandleDialKeys() || e.Character is not (>= '0' and <= '9' or '+' or '*' or '#')) return;
        SetDialerOpen(true);
        EditDialNumber(e.Character.ToString());
        e.Handled = true;
    }
    private async void OnDialKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (!CanHandleDialKeys()) return;
        if (e.Key == VirtualKey.Back && DialNumberBox.Text.Length > 0)
        {
            EditDialNumber("");
            e.Handled = true;
        }
        else if (e.Key == VirtualKey.V &&
            InputKeyboardSource.GetKeyStateForCurrentThread(VirtualKey.Control).HasFlag(CoreVirtualKeyStates.Down))
        {
            e.Handled = true;
            try
            {
                var content = Clipboard.GetContent();
                if (!content.Contains(StandardDataFormats.Text)) return;
                string number = (await content.GetTextAsync()).Trim();
                if (number.Length == 0 || !CanHandleDialKeys()) return;
                SetDialerOpen(true);
                EditDialNumber(number);
            }
            catch (COMException) { }
        }
    }
    private void OnDialBackspaceClick(object sender, RoutedEventArgs e) => EditDialNumber("");
    private void OnDialNumberChanged(object sender, TextChangedEventArgs e)
    {
        if (DialStatus is null) return;
        string number = DialNumberBox.Text.Trim();
        if (!_callScreenShown) UpdateDialNumberRegion(number);
        SetDialNumberShown(number.Length > 0);
        SetDialStatus("");
        RenderCallLogs();
    }
    private void UpdateDialNumberRegion(string number)
    {
        string region = PhoneNumberRegion.Resolve(number, allowPrefix: true);
        bool regionChanged = DialNumberRegionText.Text != region;
        DialNumberRegionText.Text = region;
        DialNumberRegionText.Visibility = region.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        if (regionChanged && region.Length > 0) AnimateEntrance(DialNumberRegionText, y: 4);
    }
    private async void OnDialSim1Click(object sender, RoutedEventArgs e) => await DialWithSlotAsync(0);
    private async void OnDialSim2Click(object sender, RoutedEventArgs e) => await DialWithSlotAsync(1);
    private void SetDialStatus(string message)
    {
        bool changed = DialStatus.Text != message;
        DialStatus.Text = message;
        DialStatus.Visibility = message.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
        if (changed && message.Length > 0) AnimateEntrance(DialStatus, y: 5);
    }
    private async Task DialWithSlotAsync(int slot, string? number = null)
    {
        string num = (number ?? DialNumberBox.Text).Trim();
        if (_callScreenShown || _dialing) return;
        if (num.Length == 0)
        {
            if (CallLogsList.Items.FirstOrDefault() is CallHistoryItem latest && !string.IsNullOrWhiteSpace(latest.Number))
                LoadDialNumber(latest.Number);
            return;
        }
        _dialing = true;
        bool clearInput = DialNumberBox.Text.Trim() == num;
        if (clearInput)
        {
            DialNumberBox.Text = "";
            SetDialNumberShown(false);
        }
        SetDialStatus($"正在使用 SIM {slot + 1} 呼叫 {num}");
        try
        {
            var res = await _ctrl.DialAsync(slot, num);
            if (!res.Ok && clearInput && DialNumberBox.Text.Length == 0) LoadDialNumber(num);
            SetDialStatus(res.Ok ? "" : $"呼叫失败：{CallErrorText(res.Error)}");
        }
        catch (Exception ex)
        {
            if (clearInput && DialNumberBox.Text.Length == 0) LoadDialNumber(num);
            SetDialStatus($"呼叫异常: {ex.Message}");
        }
        finally { _dialing = false; }
    }
    private void OnDialQuickSmsClick(object sender, RoutedEventArgs e)
    {
        var call = _ctrl.ActiveCalls.FirstOrDefault();
        string num = (call?.Number ?? DialNumberBox.Text).Trim();
        OpenSmsWithPeer(num, call?.Slot ?? _ctrl.GetDefaultSlot());
    }
    private void RenderMessages(string peer, bool animateNew = true)
    {
        int version = _smsViewVersion;
        bool blocked = _blockedSms;
        _ = RefreshMessagesAsync(peer, blocked, version, animateNew);
    }
    private async Task RefreshMessagesAsync(string peer, bool blocked, int version, bool animateNew)
    {
        List<SmsMessageRecord> msgs = string.IsNullOrWhiteSpace(peer)
            ? []
            : await Task.Run(() => _ctrl.Db.GetMessages(peer, blocked: blocked));
        if (version != _smsViewVersion || _selectedPeer is null ||
            PhoneDatabase.NormalizePeer(_selectedPeer) != PhoneDatabase.NormalizePeer(peer)) return;
        ApplyMessages(peer, blocked, msgs, animateNew);
    }
    private void ApplyMessages(string peer, bool blocked, List<SmsMessageRecord> msgs, bool animateNew)
    {
        if (string.IsNullOrWhiteSpace(peer))
        {
            ClearMessagesView();
            return;
        }
        string normalizedPeer = PhoneDatabase.NormalizePeer(peer);
        string query = _composingSms ? "" : SmsSearchBox.Text;
        bool sameView = _renderedMessagesPeer == normalizedPeer &&
            _renderedMessagesBlocked == blocked &&
            string.Equals(_renderedMessagesQuery, query, StringComparison.Ordinal) &&
            ReferenceEquals(MessagesList.ItemsSource, _messageItems);
        long previousId = sameView ? _latestRenderedMessageId : long.MaxValue;
        _renderedMessagesPeer = normalizedPeer;
        _renderedMessagesBlocked = blocked;
        _renderedMessagesQuery = query;
        _latestRenderedMessageId = msgs.Count > 0 ? msgs[^1].Id : 0;
        if (sameView && msgs.Count >= _messageItems.Count && IsIncrementalUpdate(_messageItems, msgs))
        {
            for (int i = 0; i < _messageItems.Count; i++)
            {
                if (!SameMessageContent(_messageItems[i].Message, msgs[i]))
                    _messageItems[i] = new MessageItem(msgs[i], query);
            }
            for (int i = _messageItems.Count; i < msgs.Count; i++)
            {
                bool animate = animateNew && msgs[i].Id > previousId && PageSms.Visibility == Visibility.Visible;
                _messageItems.Add(new MessageItem(msgs[i], query, animate));
            }
            if (_messageItems.Count > 0 && string.IsNullOrWhiteSpace(query))
                MessagesList.ScrollIntoView(_messageItems[^1]);
            return;
        }
        _messageItems = new ObservableCollection<MessageItem>(msgs.Select(m => new MessageItem(m, query)));
        MessagesList.ItemsSource = _messageItems;
        if (_messageItems.Count == 0) return;
        MessageItem? match = string.IsNullOrWhiteSpace(query)
            ? null
            : _messageItems.FirstOrDefault(item => MatchesSearch(item.Message, query));
        MessageItem target = match ?? _messageItems[^1];
        ScrollIntoViewAlignment alignment = match is not null ? ScrollIntoViewAlignment.Leading : ScrollIntoViewAlignment.Default;
        MessagesList.ScrollIntoView(target, alignment);
        if (MessagesList.ActualHeight == 0)
        {
            int version = _smsViewVersion;
            DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
            {
                if (version == _smsViewVersion && ReferenceEquals(MessagesList.ItemsSource, _messageItems))
                    MessagesList.ScrollIntoView(target, alignment);
            });
        }
    }
    private void OnMessageContainerContentChanging(ListViewBase sender, ContainerContentChangingEventArgs args)
    {
        if (args.ItemContainer.ContentTemplateRoot is not Border host) return;
        if (args.InRecycleQueue) { host.Child = null; return; }
        if (args.Item is not MessageItem item) return;
        var view = CreateMessageView(item);
        host.Child = view;
        if (item.Animate)
        {
            item.Animate = false;
            AnimateEntrance(view, y: 8);
        }
    }
    private static bool IsIncrementalUpdate(ObservableCollection<MessageItem> current, List<SmsMessageRecord> next)
    {
        for (int i = 0; i < current.Count; i++)
            if (current[i].Message.Id != next[i].Id) return false;
        return true;
    }
    private static bool SameMessageContent(SmsMessageRecord a, SmsMessageRecord b) =>
        a.Id == b.Id && a.Body == b.Body && a.DeliveryStatus == b.DeliveryStatus &&
        a.ReceivedParts == b.ReceivedParts && a.TotalParts == b.TotalParts;
    private static bool MatchesSearch(SmsMessageRecord message, string query)
    {
        foreach (string term in query.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries))
            if (message.Body.Contains(term, StringComparison.OrdinalIgnoreCase)) return true;
        return false;
    }
    private static Button CreateCodeCopyButton(string code, string label)
    {
        var button = CreateMessageCardAction("复制" + label);
        button.Click += (_, _) =>
        {
            var data = new DataPackage();
            data.SetText(code);
            Clipboard.SetContent(data);
            button.Content = "已复制";
        };
        return button;
    }
    private void OnCallSearchChanged(object sender, TextChangedEventArgs e)
    {
        if (CallLogsList is not null && DialNumberBox is not null) RenderCallLogs();
    }
    private void RefreshCallLogsUi()
    {
        UpdateTabBadge(CallsBadge, CallsBadgeText, _ctrl.Db.GetUnreadCount(calls: true));
        _dialHistory = null;
        _searchableCallHistory = null;
        RenderCallLogs();
        RefreshPeerDetails();
    }
    private static void UpdateTabBadge(UIElement badge, TextBlock label, int count)
    {
        label.Text = count > 99 ? "99+" : count.ToString();
        badge.Visibility = count > 0 ? Visibility.Visible : Visibility.Collapsed;
    }
    private void RenderCallLogs()
    {
        string search = CallSearchBox.Text.Trim();
        string dial = DialNumberBox.Text.Trim();
        var logs = _blockedCalls
            ? CallHistoryQuery.Find(_ctrl.Db.GetCallLogs(limit: -1, groupByNumber: true, blocked: true), search, GetCallRegion)
            : search.Length > 0
                ? CallHistoryQuery.Find(_searchableCallHistory ??= _ctrl.Db.GetCallLogs(limit: -1, groupByNumber: true), search, GetCallRegion)
                : dial.Length > 0
                    ? (_dialHistory ??= new DialHistorySearch(_ctrl.Db.GetCallLogs(limit: -1, dialedOnly: true), PinyinInitial)).Find(dial)
                    : _ctrl.Db.GetCallLogs(groupByNumber: true);
        bool selecting = _batchList == CallLogsList;
        string query = search.Length > 0 ? search : _blockedCalls ? "" : dial;
        var items = logs.Take(150).Select(call => new CallHistoryItem(call, selecting, IsRecordSelected(CallLogsList, call),
            GetCallRegion, PeerAvatar.Create(call.Number, call.DisplayName, call.ContactId), query)).ToArray();
        ReplaceRecordItems(CallLogsList, items);
        CallLogsEmpty.Text = search.Length > 0 ? "没有匹配的通话记录"
            : _blockedCalls ? "暂无拦截来电" : dial.Length > 0 ? "没有匹配的已拨号码" : "暂无通话记录";
        CallLogsEmpty.Visibility = items.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
    }
    private string GetCallRegion(string number)
    {
        if (!_callRegions.TryGetValue(number, out string? region))
            _callRegions[number] = region = PhoneNumberRegion.Resolve(number);
        return region;
    }
    private char PinyinInitial(char character)
    {
        string group = _pinyin.Lookup(character.ToString());
        return group.Length == 0 ? '\0' : group[^1];
    }
    private async void OnCallLogItemClick(object sender, ItemClickEventArgs e) => await ActivateCallRecordAsync(CallLogsList, e.ClickedItem);
    private async Task ActivateCallRecordAsync(ListView list, object item)
    {
        if (ToggleRecordSelection(list, item)) return;
        if (RecordEntry(item) is CallLogEntry call && PhoneDatabase.IsPhoneNumber(call.Number))
        {
            ClosePeerDetails();
            SetDialerOpen(true);
            int slot = _ctrl.GetSim(call.SlotId) is { Present: true, Ready: true } ? call.SlotId : _ctrl.GetDefaultSlot();
            await DialWithSlotAsync(slot, call.Number);
        }
        else if (RecordEntry(item) is ContactEntry contact) OpenPeerDetails(contact.PhoneNumber, contact.Id);
    }
    private void LoadDialNumber(string number)
    {
        ClosePeerDetails();
        SetDialerOpen(true);
        DialNumberBox.Text = number;
        DialNumberBox.Select(number.Length, 0);
        DialerPane.ChangeView(null, 0, null, true);
    }
    private void OnCallLogSmsClick(object sender, RoutedEventArgs e)
    {
        if (sender is Button { Tag: CallLogEntry call })
            OpenSmsWithPeer(call.Number, call.SlotId);
    }
    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr hWnd);
}
