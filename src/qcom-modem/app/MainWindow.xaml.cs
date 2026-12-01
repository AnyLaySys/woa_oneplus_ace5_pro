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
using Windows.UI;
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
    private bool _allowRealClose;
    private bool _layoutReady;
    private bool _compactCalls;
    private bool _dialerOpen = true;
    private bool _dialNumberShown;
    private double _dialerExtent;
    private CallTouch? _callTouch;
    private SwipeAxis _swipeAxis;
    private Storyboard? _dialerAnimation;
    private Storyboard? _dialNumberAnimation;
    private string? _selectedPeer;
    private string? _renderedMessagesPeer;
    private long _latestRenderedMessageId;
    private DialHistorySearch? _dialHistory;
    private List<CallLogEntry>? _searchableCallHistory;
    private readonly Dictionary<string, string> _callRegions = new(StringComparer.Ordinal);

    public MainWindow(PhoneAppController ctrl)
    {
        _ctrl = ctrl;
        InitializeComponent();
        BuildDialPad();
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
        AddLongPress(DialBackspaceBtn, () => DialNumberBox.Text = "");

        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);

        _hwnd = WindowNative.GetWindowHandle(this);
        var winId = Win32Interop.GetWindowIdFromWindow(_hwnd);
        _appWindow = AppWindow.GetFromWindowId(winId);
        _appWindow.SetIcon(System.IO.Path.Combine(AppContext.BaseDirectory, "Assets", "AppIcon.ico"));
        var work = DisplayArea.GetFromWindowId(winId, DisplayAreaFallback.Primary).WorkArea;
        double scale = GetDpiForWindow(_hwnd) / 96.0;
        _appWindow.MoveAndResize(new RectInt32(work.X, work.Y,
            Math.Min((int)(940 * scale), work.Width), Math.Min((int)(850 * scale), work.Height)));
        _appWindow.Closing += OnAppWindowClosing;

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
        TitleSimPills.Visibility = compact ? Visibility.Collapsed : Visibility.Visible;
        if (_compactCalls != compact)
        {
            _compactCalls = compact;
            PageCalls.ColumnDefinitions[1].Width = compact ? new GridLength(0) : GridLength.Auto;
            PageCalls.RowDefinitions[1].Height = compact ? GridLength.Auto : new GridLength(0);
            Grid.SetColumn(DialerHost, compact ? 0 : 1);
            Grid.SetRow(DialerHost, compact ? 1 : 0);
            UpdateDialerLayout();
        }
        SmsListColumn.Width = compact ? new GridLength(1, GridUnitType.Star)
            : new GridLength(Math.Clamp(RootGrid.ActualWidth * 0.42, 310, 400));
        PageSms.ColumnDefinitions[1].Width = compact ? new GridLength(0) : new GridLength(1, GridUnitType.Star);
        PageSms.ColumnSpacing = compact ? 0 : 14;
        Grid.SetColumn(SmsThreadPane, compact ? 0 : 1);
        SmsListPane.Visibility = compact && _selectedPeer != null ? Visibility.Collapsed : Visibility.Visible;
        SmsThreadPane.Visibility = _selectedPeer is null ? Visibility.Collapsed : Visibility.Visible;
        SmsBackBtn.Visibility = compact ? Visibility.Visible : Visibility.Collapsed;
        Grid.SetColumn(Sim2Card, compact ? 0 : 1);
        Grid.SetRow(Sim2Card, compact ? 1 : 0);
        SimCards.ColumnDefinitions[1].Width = compact ? new GridLength(0) : new GridLength(1, GridUnitType.Star);
    }

    private void OnSmsBackClick(object sender, RoutedEventArgs e) => ShowConversationList();

    private void ShowConversationList()
    {
        _selectedPeer = null;
        UpdateResponsiveLayout();
        AnimateEntrance(SmsListPane, x: -16, y: 0);
    }

    private void CloseSmsThread()
    {
        _renderedMessagesPeer = null;
        SmsInputBox.Text = "";
        MessagesPanel.Children.Clear();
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
        CancelConversationPress();
        _tray.Dispose();
        await _ctrl.DisposeAsync();
        Close();
    }


    private void OnTopTabClick(object sender, RoutedEventArgs e) => SelectTopTab((ToggleButton)sender);

    private void SelectTopTab(ToggleButton tab, bool resumeConversation = true)
    {
        bool switched = tab == CallsTab
            ? PageSms.Visibility == Visibility.Visible || PageSims.Visibility == Visibility.Visible
            : (tab == MessagesTab ? PageSms.Visibility : PageSims.Visibility) != Visibility.Visible;
        CallsTab.IsChecked = tab == CallsTab;
        MessagesTab.IsChecked = tab == MessagesTab;
        StatusTab.IsChecked = tab == StatusTab;
        PageSms.Visibility = tab == MessagesTab ? Visibility.Visible : Visibility.Collapsed;
        PageSims.Visibility = tab == StatusTab ? Visibility.Visible : Visibility.Collapsed;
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

        if (tab == CallsTab) RefreshCallLogsUi();
        else if (tab == MessagesTab && resumeConversation)
        {
            if (switched) RefreshVisibleSmsThread();
            RefreshConversationsUi();
        }
    }

    private void OpenSmsWithPeer(string peer, int slot)
    {
        EndBatch();
        if (MessagesTab.IsChecked != true) SelectTopTab(MessagesTab, resumeConversation: false);
        _selectedPeer = peer;
        UpdateSmsThreadHeader();
        if (slot >= 0 && slot < SmsSlotPicker.Items.Count) SmsSlotPicker.SelectedIndex = slot;
        UpdateResponsiveLayout();
        _ctrl.Db.MarkConversationRead(peer);
        RefreshConversationsUi();
        RenderMessages(peer);
        AnimateEntrance(SmsThreadPane, x: _compactCalls ? 16 : 0);
    }


    private void RefreshModemUi()
    {
        bool conn = _ctrl.Modem.IsConnected;
        var st = conn ? _ctrl.CurrentState : null;

        ConnDot.Fill = new SolidColorBrush(conn ? Color.FromArgb(255, 16, 185, 129) : Color.FromArgb(255, 209, 52, 56));
        ConnLabel.Text = conn ? "基带已连接" : "等待基带服务连接…";

        var sim1 = st?.Sims.FirstOrDefault(s => s.Slot == 0);
        var sim2 = st?.Sims.FirstOrDefault(s => s.Slot == 1);

        UpdateSimPill(sim1, Sim1PillText, DialSim1Btn, Sim1CardCarrier, Sim1CardDetails, 0);
        UpdateSimPill(sim2, Sim2PillText, DialSim2Btn, Sim2CardCarrier, Sim2CardDetails, 1);

        if (SmsSlotPicker.Items.Count >= 2)
        {
            ((ComboBoxItem)SmsSlotPicker.Items[0]).Content = sim1 is { Present: true }
                ? $"SIM 1 · {(string.IsNullOrEmpty(sim1.Carrier) ? "就绪" : sim1.Carrier)}"
                : "SIM 1 (未插卡)";
            ((ComboBoxItem)SmsSlotPicker.Items[1]).Content = sim2 is { Present: true }
                ? $"SIM 2 · {(string.IsNullOrEmpty(sim2.Carrier) ? "就绪" : sim2.Carrier)}"
                : "SIM 2 (未插卡)";
        }

        string tip = sim1 is { Present: true }
            ? $"通信 · {sim1.Carrier} {sim1.Rat} ({sim1.SignalPct}%)"
            : "通信";
        _tray.UpdateTooltip(tip);
    }

    private static void UpdateSimPill(
        SimSlotInfo? sim, TextBlock pillText, Button dialBtn,
        TextBlock cardCarrier, TextBlock cardDetails, int slotIdx)
    {
        if (sim is null || !sim.Present)
        {
            pillText.Text = "未插卡";
            dialBtn.IsEnabled = false;
            ToolTipService.SetToolTip(dialBtn, "未插卡");
            cardCarrier.Text = "未插卡";
            cardDetails.Text = "该卡槽当前未检测到 SIM 卡。插入第二张卡后将自动激活双卡选项。";
            return;
        }

        string carrier = string.IsNullOrWhiteSpace(sim.Carrier) ? $"SIM {slotIdx + 1}" : sim.Carrier;
        string ims = sim.IsImsRegistered ? " · IMS/VoNR" : "";
        pillText.Text = sim.Active
            ? $"{carrier} {sim.Rat} {sim.SignalPct}%{ims}"
            : $"{carrier} (待机)";

        dialBtn.IsEnabled = sim.Ready || sim.Active;
        ToolTipService.SetToolTip(dialBtn, pillText.Text);
        cardCarrier.Text = carrier;
        cardDetails.Text =
            $"{(sim.Active ? "活动主卡" : "待机副卡")} · {(sim.Ready ? "已就绪" : "初始化中")}\n" +
            $"{sim.Rat} · 信号 {sim.SignalPct}% · IMS {(sim.IsImsRegistered ? "已注册" : "未注册")}";
    }


    private void OnCallPageSizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (_layoutReady) UpdateDialerLayout();
    }

    private void UpdateDialerLayout()
    {
        _dialerAnimation?.Stop();
        _dialerAnimation = null;
        double pane = GetDialerPaneHeight(_dialNumberShown);
        _dialerExtent = pane > 0 ? pane + DialerGap : 0;
        DialerPane.Width = _compactCalls ? double.NaN : pane;
        DialerPane.Height = _compactCalls ? pane : double.NaN;
        DialerPane.HorizontalAlignment = _compactCalls ? HorizontalAlignment.Stretch : HorizontalAlignment.Left;
        DialerPane.VerticalAlignment = _compactCalls ? VerticalAlignment.Top : VerticalAlignment.Stretch;
        DialerPane.Margin = _compactCalls ? new Thickness(0, DialerGap, 0, 0) : new Thickness(DialerGap, 0, 0, 0);
        ApplyDialerState();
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
        if (_dialerOpen == open) return;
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
        if (e.Pointer.PointerDeviceType != PointerDeviceType.Touch || _callTouch is not null) return;

        var area = ReferenceEquals(sender, DialerHost) ? CallTouchArea.Dialer
            : ReferenceEquals(sender, DialerBottomEdge) ? CallTouchArea.BottomEdge
            : ReferenceEquals(sender, PageContacts) ? CallTouchArea.Contacts : CallTouchArea.History;
        var source = e.OriginalSource as UIElement ?? (UIElement)sender;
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

    private void OnCallTouchReleased(object sender, PointerRoutedEventArgs e)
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
                object item = row.DataContext is CallHistoryItem history ? history : row;
                e.Handled = true;
                if (!ToggleRecordSelection(list, item) && item is CallHistoryItem call)
                    LoadDialNumber(call.Number);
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
            DialNumberPanel.Height = height;
            DialNumberPanel.Visibility = shown ? Visibility.Visible : Visibility.Collapsed;
            if (_compactCalls && _dialerAnimation is null) DialerHost.Height = _dialerOpen ? _dialerExtent : 0;
            _dialNumberAnimation = null;
            animation.Stop();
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
                    Text = letters, FontSize = 11, CharacterSpacing = 85,
                    Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
                    TextAlignment = TextAlignment.Center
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

    private void EditDialNumber(string value)
    {
        string number = DialNumberBox.Text;
        int start = DialNumberBox.SelectionStart;
        int end = start + DialNumberBox.SelectionLength;
        if (value.Length == 0 && start == end && start > 0) start--;
        DialNumberBox.Text = number[..start] + value + number[end..];
        DialNumberBox.Select(start + value.Length, 0);
    }

    private bool CanHandleDialKeys() => PageCalls.Visibility == Visibility.Visible && !_callPageMoving &&
        RootGrid.XamlRoot is { } root && FocusManager.GetFocusedElement(root) is not TextBox;

    private void OnDialCharacterReceived(UIElement sender, CharacterReceivedRoutedEventArgs e)
    {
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
        string region = PhoneNumberRegion.Resolve(number, allowPrefix: true);
        bool regionChanged = DialNumberRegionText.Text != region;
        DialNumberRegionText.Text = region;
        DialNumberRegionText.Visibility = region.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        if (regionChanged && region.Length > 0) AnimateEntrance(DialNumberRegionText, y: 4);
        SetDialNumberShown(number.Length > 0);
        SetDialStatus("");
        RenderCallLogs();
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
        if (string.IsNullOrEmpty(num)) return;
        SetDialStatus($"正在使用 SIM {slot + 1} 呼叫 {num}...");
        try
        {
            var res = await _ctrl.DialAsync(slot, num);
            SetDialStatus(res.Ok ? "" : $"呼叫失败：{CallErrorText(res.Error)}");
        }
        catch (Exception ex)
        {
            SetDialStatus($"呼叫异常: {ex.Message}");
        }
    }

    private void OnDialQuickSmsClick(object sender, RoutedEventArgs e)
    {
        string num = DialNumberBox.Text.Trim();
        OpenSmsWithPeer(num, _ctrl.GetDefaultSlot());
    }


    private void UpdateCallBanner()
    {
        var calls = _ctrl.ActiveCalls;
        var audio = _ctrl.CurrentState?.Audio;
        CallMuteBtn.IsEnabled = CallSpeakerBtn.IsEnabled = audio?.Ready == true;
        CallMuteBtn.IsChecked = audio?.Mute == true;
        CallSpeakerBtn.IsChecked = audio?.Route == "speaker";
        if (calls.Count == 0)
        {
            AnimatePanelVisibility(ActiveCallBanner, false, RootGrid.ActualWidth);
            AnimatePanelVisibility(InCallDtmfPanel, false, ActiveCallBanner.ActualWidth);
            CallDtmfToggleBtn.IsChecked = false;
            _callClockTimer.Stop();
            return;
        }

        var c = calls[0];
        if (!_callClockTimer.IsEnabled) _callClockTimer.Start();

        var sim = _ctrl.GetSim(c.Slot);
        CallSimBadge.Background = (SolidColorBrush)Application.Current.Resources[c.Slot == 1 ? "Sim2BadgeBrush" : "Sim1BadgeBrush"];
        CallSimBadgeText.Text = sim is { Carrier.Length: > 0 } ? $"SIM {c.Slot + 1} · {sim.Carrier}" : $"SIM {c.Slot + 1}";
        CallModeText.Text = c.Mode;

        string num = string.IsNullOrWhiteSpace(c.Number) ? "未知号码" : c.Number;
        string name = _ctrl.Db.ResolveDisplayName(num);
        CallPeerTitle.Text = name == num ? num : $"{name} ({num})";

        CallAnswerBtn.Visibility = c.IsIncoming ? Visibility.Visible : Visibility.Collapsed;
        InCallControlsRow.Visibility = c.IsIncoming ? Visibility.Collapsed : Visibility.Visible;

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
                "incoming" or "waiting" or "setup" or "pre_alerting" => "来电响铃中...",
                "dialing" => "正在拨号...",
                "alerting" => "对方响铃中...",
                "held" => "通话保持中",
                "disconnecting" => "正在挂断...",
                _ => c.State,
            };
        }
        AnimatePanelVisibility(ActiveCallBanner, true, RootGrid.ActualWidth);
    }

    private async void OnAnswerCallClick(object sender, RoutedEventArgs e)
    {
        var c = _ctrl.ActiveCalls.FirstOrDefault();
        if (c == null) return;
        CallAnswerBtn.IsEnabled = false;
        try { ShowCallResult(await _ctrl.AnswerAsync(c.Slot, c.CallId), "接听"); }
        finally { CallAnswerBtn.IsEnabled = true; }
    }

    private async void OnHangupCallClick(object sender, RoutedEventArgs e)
    {
        var c = _ctrl.ActiveCalls.FirstOrDefault();
        if (c == null) return;
        CallHangupBtn.IsEnabled = false;
        try { ShowCallResult(await _ctrl.HangupAsync(c.Slot, c.CallId), "挂断"); }
        finally { CallHangupBtn.IsEnabled = true; }
    }

    private void ShowCallResult(PipeCommandResult result, string action)
    {
        SetDialStatus(result.Ok ? "" : $"{action}失败：{CallErrorText(result.Error)}");
    }

    private static string CallErrorText(string? error) => error switch
    {
        "radio_off" => "蜂窝无线电已关闭，请在 Windows 设置中打开手机网络并关闭飞行模式",
        "no_network" => "未找到可用语音网络，请检查蜂窝信号与 IMS 注册状态",
        "inactive_slot" => "请先在双卡与状态页面切换到所选 SIM",
        "dial_failed" => "基带拒绝拨号，请检查蜂窝网络状态",
        "hangup_failed" => "基带拒绝挂断，已重新同步通话状态，请重试",
        "answer_failed" => "基带拒绝接听，请检查通话是否已结束",
        _ => error ?? "未知错误",
    };

    private async void OnToggleMuteClick(object sender, RoutedEventArgs e)
    {
        bool muted = CallMuteBtn.IsChecked == true;
        var result = await _ctrl.SetAudioAsync(mute: muted);
        if (!result.Ok) { SetDialStatus("静音设置失败，通话音频未连接"); UpdateCallBanner(); }
    }

    private async void OnToggleSpeakerClick(object sender, RoutedEventArgs e)
    {
        string route = CallSpeakerBtn.IsChecked == true ? "speaker" : "earpiece";
        var result = await _ctrl.SetAudioAsync(route: route);
        if (!result.Ok) { SetDialStatus("音频切换失败，通话音频未连接"); UpdateCallBanner(); }
    }

    private void OnToggleDtmfPadClick(object sender, RoutedEventArgs e)
    {
        AnimatePanelVisibility(InCallDtmfPanel, CallDtmfToggleBtn.IsChecked == true, ActiveCallBanner.ActualWidth);
    }

    private async void OnDtmfKeyClick(object sender, RoutedEventArgs e)
    {
        var c = _ctrl.ActiveCalls.FirstOrDefault();
        if (c != null && sender is Button b && b.Tag is string digit)
        {
            await _ctrl.SendDtmfAsync(c.Slot, c.CallId, digit);
        }
    }


    private void RenderMessages(string peer)
    {
        MessagesPanel.Children.Clear();
        string normalizedPeer = PhoneDatabase.NormalizePeer(peer);
        long previousId = _renderedMessagesPeer == normalizedPeer ? _latestRenderedMessageId : long.MaxValue;
        _renderedMessagesPeer = normalizedPeer;
        _latestRenderedMessageId = 0;
        if (string.IsNullOrWhiteSpace(peer)) return;
        var msgs = _ctrl.Db.GetMessages(peer);

        foreach (var m in msgs)
        {
            _latestRenderedMessageId = Math.Max(_latestRenderedMessageId, m.Id);
            bool animate = m.Id > previousId && PageSms.Visibility == Visibility.Visible;
            bool received = !m.IsOutgoing && m.DeliveryStatus != "receiving";
            string? code = received ? SmsVerificationCode.Find(m.Body) : null;
            if (received && code is null && SmsCarrierCard.Parse(m.PeerNumber, m.Body) is { } carrierCard)
            {
                var card = CreateCarrierMessage(m, carrierCard);
                MessagesPanel.Children.Add(card);
                if (animate) AnimateEntrance(card);
                continue;
            }
            var bubble = CreateMessage(m, code);
            MessagesPanel.Children.Add(bubble);
            if (animate) AnimateEntrance(bubble);
        }

        MessagesScroll.UpdateLayout();
        MessagesScroll.ChangeView(null, MessagesScroll.ScrollableHeight, null);
    }

    private static Button CreateVerificationCopyButton(string code)
    {
        var button = CreateMessageCardAction("复制验证码");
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
        _dialHistory = null;
        _searchableCallHistory = null;
        RenderCallLogs();
    }

    private void RenderCallLogs()
    {
        PrepareRecordRefresh(CallLogsList);
        string search = CallSearchBox.Text.Trim();
        string dial = DialNumberBox.Text.Trim();
        var logs = search.Length > 0
            ? CallHistoryQuery.Find(_searchableCallHistory ??= _ctrl.Db.GetCallLogs(limit: -1, groupByNumber: true), search, GetCallRegion)
            : dial.Length > 0
                ? (_dialHistory ??= new DialHistorySearch(_ctrl.Db.GetCallLogs(limit: -1, dialedOnly: true), PinyinInitial)).Find(dial)
                : _ctrl.Db.GetCallLogs(groupByNumber: true);
        bool selecting = _batchList == CallLogsList;
        var items = logs.Take(150).Select(call => new CallHistoryItem(call, selecting, GetCallRegion,
            CreateRecordMarker(CallLogsList, call, call.Number, call.DisplayName, call.ContactId))).ToArray();
        ReplaceRecordItems(CallLogsList, items);
        CallLogsEmpty.Text = search.Length > 0 ? "没有匹配的通话记录"
            : dial.Length > 0 ? "没有匹配的已拨号码" : "暂无通话记录";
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

    private void OnCallLogItemClick(object sender, ItemClickEventArgs e)
    {
        if (e.ClickedItem is CallHistoryItem item && !ToggleRecordSelection(CallLogsList, item))
            LoadDialNumber(item.Number);
    }

    private void LoadDialNumber(string number)
    {
        SetDialerOpen(true);
        DialNumberBox.Text = number;
        DialNumberBox.Select(number.Length, 0);
        DialerPane.ChangeView(null, 0, null, true);
    }

    private async void OnCallLogDialClick(object sender, RoutedEventArgs e)
    {
        if (sender is Button { Tag: CallLogEntry call })
            await DialWithSlotAsync(call.SlotId, call.Number);
    }

    private void OnCallLogSmsClick(object sender, RoutedEventArgs e)
    {
        if (sender is Button { Tag: CallLogEntry call })
            OpenSmsWithPeer(call.Number, call.SlotId);
    }


    private async void OnSwitchToSim1Click(object sender, RoutedEventArgs e) => await _ctrl.SwitchSlotAsync(0);
    private async void OnSwitchToSim2Click(object sender, RoutedEventArgs e) => await _ctrl.SwitchSlotAsync(1);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr hWnd);
}

