using Microsoft.UI.Input;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Modem.Core.Models;
using Modem.Core.Sms;
using Modem.Core.Storage;
using Windows.Foundation;
using Windows.System;
using CoreVirtualKeyStates = Windows.UI.Core.CoreVirtualKeyStates;
namespace Modem.App;
public sealed partial class MainWindow
{
    private sealed record ConversationPress(Pointer Pointer, UIElement Source, Border Row, Point Origin);
    private readonly DispatcherTimer _conversationHoldTimer = new() { Interval = TimeSpan.FromMilliseconds(400) };
    private ConversationPress? _conversationPress;
    private bool _conversationHeld;
    private bool _smsWindowActive;
    private bool _sendingSms;
    private void RegisterConversationTouch()
    {
        _conversationHoldTimer.Tick += OnConversationHold;
        ConversationListView.AddHandler(UIElement.PointerPressedEvent, new PointerEventHandler(OnConversationPressed), true);
        ConversationListView.PreviewKeyDown += (_, _) => _conversationHeld = false;
        RootGrid.AddHandler(UIElement.PointerMovedEvent, new PointerEventHandler(OnConversationMoved), true);
        var ended = new PointerEventHandler(OnConversationPointerEnded);
        RootGrid.AddHandler(UIElement.PointerReleasedEvent, ended, true);
        RootGrid.AddHandler(UIElement.PointerCanceledEvent, ended, true);
        RootGrid.AddHandler(UIElement.PointerCaptureLostEvent, ended, true);
    }
    private void OnConversationPressed(object sender, PointerRoutedEventArgs e)
    {
        _conversationHeld = false;
        if (_conversationPress is not null)
        {
            CancelConversationPress();
            return;
        }
        if (_composingSms || _batchList is not null ||
            (e.Pointer.PointerDeviceType != PointerDeviceType.Touch && !e.GetCurrentPoint(ConversationListView).Properties.IsLeftButtonPressed) ||
            e.OriginalSource is not UIElement source) return;
        for (DependencyObject? element = source; element is not null && element is not ListViewItem;
             element = VisualTreeHelper.GetParent(element))
        {
            if (element is not Border { Tag: ConversationSummary } row) continue;
            _conversationPress = new ConversationPress(e.Pointer, source, row, e.GetCurrentPoint(ConversationListView).Position);
            _conversationHoldTimer.Start();
            return;
        }
    }
    private void OnConversationMoved(object sender, PointerRoutedEventArgs e)
    {
        if (_conversationPress is not { } press || e.Pointer.PointerId != press.Pointer.PointerId) return;
        Point point = e.GetCurrentPoint(ConversationListView).Position;
        if (Math.Abs(point.X - press.Origin.X) > 8 || Math.Abs(point.Y - press.Origin.Y) > 8)
            CancelConversationPress();
    }
    private void OnConversationPointerEnded(object sender, PointerRoutedEventArgs e)
    {
        if (_conversationPress?.Pointer.PointerId == e.Pointer.PointerId) CancelConversationPress();
    }
    private void CancelConversationPress()
    {
        _conversationPress = null;
        _conversationHoldTimer.Stop();
    }
    private void OnConversationHold(object? sender, object e)
    {
        var press = _conversationPress;
        CancelConversationPress();
        if (_composingSms || press is null || !press.Row.IsLoaded || _batchList is not null ||
            PageSms.Visibility != Visibility.Visible || SmsListPane.Visibility != Visibility.Visible) return;
        _conversationHeld = true;
        FindCallPointerCapture(press.Source, press.Pointer)?.ReleasePointerCapture(press.Pointer);
        if (_blockedSms)
        {
            ShowRecordMenu(press.Row, press.Row.Tag);
            return;
        }
        BeginBatch(ConversationListView, RecordKey(press.Row.Tag));
    }
    private void OnSmsWindowActivated(object sender, WindowActivatedEventArgs e)
    {
        bool active = e.WindowActivationState != WindowActivationState.Deactivated;
        if (_smsWindowActive == active) return;
        _smsWindowActive = active;
        if (RefreshVisibleSmsThread()) RefreshConversationsUi();
    }
    private bool RefreshVisibleSmsThread(string? updatedPeer = null)
    {
        if (!_smsWindowActive || PageSms.Visibility != Visibility.Visible ||
            SmsThreadPane.Visibility != Visibility.Visible || _selectedPeer is not { } peer ||
            (updatedPeer is not null && PhoneDatabase.NormalizePeer(updatedPeer) != PhoneDatabase.NormalizePeer(peer)))
            return false;
        _ctrl.Db.MarkConversationRead(peer, _blockedSms);
        RenderMessages(peer);
        return true;
    }
    private void RefreshMessagesUi(string updatedPeer)
    {
        RefreshVisibleSmsThread(updatedPeer);
        RefreshConversationsUi();
    }
    private void RefreshConversationsUi()
    {
        UpdateTabBadge(MessagesBadge, MessagesBadgeText, _ctrl.Db.GetUnreadCount());
        if (_composingSms) { RenderSmsRecipientOptions(); return; }
        string filter = SmsSearchBox.Text;
        var list = _ctrl.Db.GetConversations(filter, _blockedSms);
        bool selecting = _batchList == ConversationListView;
        var items = list.Select(conversation => new ConversationItem(conversation, selecting, IsRecordSelected(ConversationListView, conversation),
            PeerAvatar.Create(conversation.PeerNumber, conversation.DisplayName, conversation.ContactId), query: filter)).ToArray();
        ReplaceRecordItems(ConversationListView, items);
        ConversationsEmpty.Text = string.IsNullOrWhiteSpace(filter) ? (_blockedSms ? "暂无拦截信息" : "暂无信息") : "没有匹配的信息";
        ConversationsEmpty.Visibility = items.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
    }
    private void OnSmsSearchChanged(object sender, TextChangedEventArgs e)
    {
        if (ConversationsEmpty is null) return;
        RefreshConversationsUi();
        if (!_composingSms && _selectedPeer is { } peer) RenderMessages(peer, animateNew: false);
    }
    private void OnNewSmsClick(object sender, RoutedEventArgs e)
    {
        if (_sendingSms) return;
        if (_composingSms) CommitSmsRecipientInput();
        else BeginSmsComposition();
    }
    private void OnConversationClick(object sender, ItemClickEventArgs e)
    {
        if (_conversationHeld || e.ClickedItem is not ConversationItem item) return;
        if (_composingSms) AddSmsRecipient(item.Conversation.PeerNumber);
        else if (!ToggleRecordSelection(ConversationListView, item))
            OpenSmsWithPeer(item.Conversation.PeerNumber, item.Conversation.LastSlotId, blocked: _blockedSms,
                knownName: item.Conversation.DisplayName, conversationItem: item);
    }
    private void UpdateSmsThreadHeader(string? knownName = null)
    {
        if (_selectedPeer is not { } peer) return;
        string? name = knownName is not null
            ? (knownName == peer ? null : knownName)
            : _ctrl.Db.GetContactName(peer);
        SmsThreadName.Text = name ?? "";
        SmsThreadName.Visibility = name is null ? Visibility.Collapsed : Visibility.Visible;
        SmsThreadNumber.Text = peer;
        SmsThreadNumber.FontSize = name is null ? 20 : 15;
        SmsThreadNumber.FontWeight = name is null ? FontWeights.Bold : FontWeights.Normal;
        SmsThreadCallBtn.IsEnabled = PhoneDatabase.IsPhoneNumber(peer);
    }
    private void OnEditCurrentSmsPeerClick(object sender, RoutedEventArgs e)
    {
        if (_selectedPeer is not { } peer) return;
        var conversation = _ctrl.Db.GetConversation(peer, _blockedSms) ?? new ConversationSummary { PeerNumber = peer };
        ShowRecordMenu(SmsThreadEditBtn, conversation);
    }
    private async void OnCallCurrentSmsPeerClick(object sender, RoutedEventArgs e)
    {
        if (_selectedPeer is { } peer && PhoneDatabase.IsPhoneNumber(peer))
            await DialWithSlotAsync(_smsSlot, peer);
    }
    private void OnSmsInputChanged(object sender, TextChangedEventArgs e)
    {
        if (SmsSendButton is not null) UpdateSmsComposer();
    }
    private void UpdateSmsComposer()
    {
        bool hasText = !string.IsNullOrWhiteSpace(SmsInputBox.Text);
        bool recipient = _composingSms ? (string.IsNullOrWhiteSpace(SmsSearchBox.Text) ? _smsRecipients.Count > 0 : ValidSmsRecipientInput(SmsSearchBox.Text)) : _selectedPeer is { } peer && ValidSmsRecipient(peer);
        bool enabled = !_sendingSms && hasText && recipient;
        bool ready = IsSmsSlotReady(_smsSlot);
        bool otherReady = IsSmsSlotReady(1 - _smsSlot);
        if (!ready && otherReady) _smsSlot = 1 - _smsSlot;
        SmsSlotNumber.Text = (_smsSlot + 1).ToString();
        SmsSlotButton.IsEnabled = !_sendingSms && ready && otherReady;
        string slotLabel = $"SIM {_smsSlot + 1}";
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(SmsSlotButton, slotLabel + "，切换发送卡");
        ToolTipService.SetToolTip(SmsSlotButton, SmsSlotButton.IsEnabled ? slotLabel + "，点击切换" : slotLabel);
        SmsSendButton.IsEnabled = enabled && (ready || otherReady);
        string sendLabel = "用 " + slotLabel + " 发送";
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(SmsSendButton, sendLabel);
        ToolTipService.SetToolTip(SmsSendButton, sendLabel);
        SmsInputBox.IsEnabled = !_sendingSms;
        if (_composingSms)
        {
            SmsSearchBox.IsEnabled = SmsNewButton.IsEnabled = SmsListActionButton.IsEnabled = ConversationListView.IsEnabled = !_sendingSms;
            RecipientCallsTab.IsEnabled = RecipientMessagesTab.IsEnabled = RecipientContactsTab.IsEnabled = !_sendingSms;
            foreach (var chip in SmsRecipientChips.Children.OfType<Button>()) chip.IsEnabled = !_sendingSms;
        }
        SmsSegmentLabel.Visibility = hasText ? Visibility.Visible : Visibility.Collapsed;
        if (!hasText) return;
        var segments = SmsSegmentHelper.Measure(SmsInputBox.Text);
        SmsSegmentLabel.Text = $"{segments.SegmentCount} 段 · 剩余 {segments.RemainingInSegment} 字";
    }
    private void OnSmsInputKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key != VirtualKey.Enter || InputKeyboardSource.GetKeyStateForCurrentThread(VirtualKey.Shift).HasFlag(CoreVirtualKeyStates.Down)) return;
        e.Handled = true;
        _ = SendSmsCompositionAsync(_smsSlot);
    }
    private bool IsSmsSlotReady(int slot) => _ctrl.GetSim(slot) is { Present: true, Ready: true };
    private void OnSmsSlotClick(object sender, RoutedEventArgs e)
    {
        if (_sendingSms || !IsSmsSlotReady(1 - _smsSlot)) return;
        _smsSlot = 1 - _smsSlot;
        UpdateSmsComposer();
    }
    private async void OnSendSmsClick(object sender, RoutedEventArgs e) => await SendSmsCompositionAsync(_smsSlot);
}
