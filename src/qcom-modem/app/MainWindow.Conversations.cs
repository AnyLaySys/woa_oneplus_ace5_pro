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
        if (_batchList is not null || e.Pointer.PointerDeviceType != PointerDeviceType.Touch ||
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
        if (press is null || !press.Row.IsLoaded || _batchList is not null ||
            PageSms.Visibility != Visibility.Visible || SmsListPane.Visibility != Visibility.Visible) return;

        _conversationHeld = true;
        FindCallPointerCapture(press.Source, press.Pointer)?.ReleasePointerCapture(press.Pointer);
        var position = ConversationListView.TransformToVisual(press.Row).TransformPoint(press.Origin);
        ShowRecordMenu(press.Row, press.Row.Tag, position);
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

        _ctrl.Db.MarkConversationRead(peer);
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
        string filter = SmsSearchBox.Text;
        var list = _ctrl.Db.GetConversations(filter);
        int totalUnread = string.IsNullOrWhiteSpace(filter) ? list.Sum(c => c.UnreadCount) : _ctrl.Db.GetUnreadSmsCount();
        MessagesBadge.Value = totalUnread;
        MessagesBadge.Visibility = totalUnread > 0 ? Visibility.Visible : Visibility.Collapsed;

        PrepareRecordRefresh(ConversationListView);
        var items = list.Select(conversation => new ConversationItem(conversation,
            CreateRecordMarker(ConversationListView, conversation, conversation.PeerNumber,
                conversation.DisplayName, conversation.ContactId, conversation.UnreadCount))).ToArray();
        ReplaceRecordItems(ConversationListView, items);
        ConversationsEmpty.Text = string.IsNullOrWhiteSpace(filter) ? "暂无信息" : "没有匹配的信息";
        ConversationsEmpty.Visibility = items.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private void OnSmsSearchChanged(object sender, TextChangedEventArgs e)
    {
        if (ConversationsEmpty is not null) RefreshConversationsUi();
    }

    private async void OnNewSmsClick(object sender, RoutedEventArgs e)
    {
        EndBatch();
        var number = new TextBox { Header = "收件人号码", MaxLength = 31 };
        var dialog = new ContentDialog
        {
            XamlRoot = RootGrid.XamlRoot,
            Title = "新建信息",
            Content = number,
            PrimaryButtonText = "继续",
            CloseButtonText = "取消",
            IsPrimaryButtonEnabled = false,
        };
        number.TextChanged += (_, _) => dialog.IsPrimaryButtonEnabled = !string.IsNullOrWhiteSpace(number.Text);
        if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;

        OpenSmsWithPeer(number.Text.Trim(), _ctrl.GetDefaultSlot());
        SmsInputBox.Focus(FocusState.Programmatic);
    }

    private void OnConversationClick(object sender, ItemClickEventArgs e)
    {
        if (!_conversationHeld && e.ClickedItem is ConversationItem item && !ToggleRecordSelection(ConversationListView, item))
            OpenSmsWithPeer(item.Conversation.PeerNumber, item.Conversation.LastSlotId);
    }

    private void UpdateSmsThreadHeader()
    {
        if (_selectedPeer is not { } peer) return;
        string? name = _ctrl.Db.GetContactName(peer);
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
        var conversation = _ctrl.Db.GetConversation(peer) ?? new ConversationSummary { PeerNumber = peer };
        ShowRecordMenu(SmsThreadEditBtn, conversation);
    }

    private async void OnCallCurrentSmsPeerClick(object sender, RoutedEventArgs e)
    {
        if (_selectedPeer is { } peer && PhoneDatabase.IsPhoneNumber(peer))
            await _ctrl.DialAsync(Math.Max(0, SmsSlotPicker.SelectedIndex), peer);
    }

    private void OnSmsInputChanged(object sender, TextChangedEventArgs e)
    {
        if (SmsSendBtn is not null) UpdateSmsComposer();
    }

    private void UpdateSmsComposer()
    {
        bool hasText = !string.IsNullOrWhiteSpace(SmsInputBox.Text);
        SmsSendBtn.IsEnabled = !_sendingSms && hasText;
        SmsSegmentLabel.Visibility = hasText ? Visibility.Visible : Visibility.Collapsed;
        if (!hasText) return;
        var segments = SmsSegmentHelper.Measure(SmsInputBox.Text);
        SmsSegmentLabel.Text = $"{segments.SegmentCount} 段 · 剩余 {segments.RemainingInSegment} 字";
    }

    private void OnSmsInputKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key != VirtualKey.Enter ||
            InputKeyboardSource.GetKeyStateForCurrentThread(VirtualKey.Shift).HasFlag(CoreVirtualKeyStates.Down)) return;
        e.Handled = true;
        OnSendSmsClick(sender, new RoutedEventArgs());
    }

    private async void OnSendSmsClick(object sender, RoutedEventArgs e)
    {
        string text = SmsInputBox.Text.Trim();
        if (_sendingSms || _selectedPeer is not { } peer || text.Length == 0) return;

        int slot = Math.Max(0, SmsSlotPicker.SelectedIndex);
        _sendingSms = true;
        SmsInputBox.Text = "";
        try
        {
            await _ctrl.SendSmsAsync(slot, peer, text);
            RefreshMessagesUi(peer);
        }
        finally
        {
            _sendingSms = false;
            UpdateSmsComposer();
        }
    }
}
