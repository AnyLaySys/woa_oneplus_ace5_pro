using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Modem.Core.Models;
using Modem.Core.Storage;
using Windows.Foundation;

namespace Modem.App;

public sealed partial class MainWindow
{
    private ListView? _batchList;
    private readonly Dictionary<object, CheckBox> _recordChecks = new();
    private readonly HashSet<object> _selectedRecordKeys = new();
    private bool _updatingChecks;
    private MenuFlyout? _rowMenu;

    private static object RecordEntry(object item) => item switch
    {
        CallHistoryItem history => history.Call,
        ConversationItem conversation => conversation.Conversation,
        FrameworkElement { Tag: { } record } => record,
        _ => item,
    };

    private static object RecordKey(object item) => RecordEntry(item) switch
    {
        CallLogEntry call => PhoneDatabase.NormalizePhoneNumber(call.Number) is { Length: > 0 } number ? number : call.Id,
        ContactEntry contact => contact.Id,
        ConversationSummary conversation => PhoneDatabase.NormalizePeer(conversation.PeerNumber),
        var entry => entry,
    };

    private void PrepareRecordRefresh(ListView list)
    {
        if (_batchList == list) _recordChecks.Clear();
    }

    private void ReplaceRecordItems(ListView list, IEnumerable<object> items)
    {
        list.ItemsSource = items;
        if (_batchList != list) return;
        _selectedRecordKeys.IntersectWith(_recordChecks.Keys);
        UpdateBatchActions();
    }

    private FrameworkElement CreateRecordCheck(object entry, string label)
    {
        object key = RecordKey(entry);
        var check = new CheckBox
        {
            Width = 24,
            MinWidth = 0,
            MinHeight = 44,
            Padding = new Thickness(0),
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            IsChecked = _selectedRecordKeys.Contains(key),
        };
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(check, "选择 " + label);
        check.Checked += (_, _) => SetRecordChecked(key, true);
        check.Unchecked += (_, _) => SetRecordChecked(key, false);
        _recordChecks.Add(key, check);
        return new Grid { Width = 44, Children = { check } };
    }

    private void SetRecordChecked(object key, bool selected)
    {
        if (selected) _selectedRecordKeys.Add(key);
        else _selectedRecordKeys.Remove(key);
        if (!_updatingChecks) UpdateBatchActions();
    }

    private bool ToggleRecordSelection(ListView list, object item)
    {
        if (_batchList != list) return false;
        if (_recordChecks.TryGetValue(RecordKey(item), out var check))
            check.IsChecked = check.IsChecked != true;
        return true;
    }

    private void OnBeginCallBatchClick(object sender, RoutedEventArgs e) => BeginBatch(CallLogsList);
    private void OnBeginMessageBatchClick(object sender, RoutedEventArgs e) => BeginBatch(ConversationListView);
    private void OnBeginContactBatchClick(object sender, RoutedEventArgs e) => BeginBatch(ContactsList);
    private void OnEndBatchClick(object sender, RoutedEventArgs e) => EndBatch();

    private void BeginBatch(ListView list)
    {
        if (_batchList == list) return;
        EndBatch();
        _batchList = list;
        if (list == ContactsList) list.IsItemClickEnabled = true;
        RefreshBatchList(list);
        AnimatePanelVisibility(BatchPanel, true, PageViewport.ActualWidth);
    }

    private void EndBatch()
    {
        if (_batchList is not { } list) return;
        _batchList = null;
        _recordChecks.Clear();
        _selectedRecordKeys.Clear();
        if (list == ContactsList) list.IsItemClickEnabled = false;
        RefreshBatchList(list);
        AnimatePanelVisibility(BatchPanel, false, PageViewport.ActualWidth);
    }

    private void RefreshBatchList(ListView list)
    {
        if (list == CallLogsList) RenderCallLogs();
        else if (list == ContactsList) RefreshContactsUi();
        else RefreshConversationsUi();
    }

    private void UpdateBatchActions()
    {
        if (_batchList is null) return;
        int selected = _selectedRecordKeys.Count;
        BatchCount.Text = $"已选 {selected} 项";
        BatchActionsButton.IsEnabled = selected > 0;
        BatchSelectAllButton.IsEnabled = _recordChecks.Count > 0;
        BatchSelectAllButton.Content = selected > 0 && selected == _recordChecks.Count ? "取消全选" : "全选";
    }

    private void OnBatchSelectAllClick(object sender, RoutedEventArgs e)
    {
        bool select = _selectedRecordKeys.Count != _recordChecks.Count;
        _updatingChecks = true;
        foreach (var check in _recordChecks.Values) check.IsChecked = select;
        _updatingChecks = false;
        UpdateBatchActions();
    }

    private void OnBatchActionsClick(object sender, RoutedEventArgs e)
    {
        if (_batchList is not { } list) return;
        var entries = list.Items.Where(item => _selectedRecordKeys.Contains(RecordKey(item))).Select(RecordEntry).ToArray();
        if (entries.Length == 0) return;
        var menu = new MenuFlyout();
        if (list == ConversationListView) AddPinActions(menu, entries.Cast<ConversationSummary>().ToArray(), list);
        AddBlacklistAction(menu, entries, list);
        AddDeleteAction(menu, list, entries);
        menu.ShowAt(BatchActionsButton);
    }

    private static MenuFlyoutItem MenuAction(string text, Action action, bool enabled = true)
    {
        var item = new MenuFlyoutItem { Text = text, IsEnabled = enabled };
        item.Click += (_, _) => action();
        return item;
    }

    private void OnRecordContextRequested(UIElement sender, ContextRequestedEventArgs e)
    {
        if (sender is not FrameworkElement row) return;
        e.Handled = true;
        if (row.Tag is ConversationSummary && _conversationHeld) return;
        ShowRecordMenu(row, row.Tag, e.TryGetPosition(row, out Point position) ? position : null);
    }

    private void ShowRecordMenu(FrameworkElement anchor, object? entry, Point? position = null)
    {
        if (_batchList is not null || _rowMenu is not null) return;
        var menu = new MenuFlyout();
        switch (entry)
        {
            case CallLogEntry call:
                bool hasNumber = PhoneDatabase.IsPhoneNumber(call.Number);
                menu.Items.Add(MenuAction("呼叫前编辑", () =>
                {
                    LoadDialNumber(call.Number);
                    DialNumberBox.Focus(FocusState.Programmatic);
                }, hasNumber));
                menu.Items.Add(MenuAction("复制号码", () => CopyNumber(call.Number), hasNumber));
                menu.Items.Add(MenuAction("新建联系人", () => EditContact(number: call.Number), hasNumber));
                menu.Items.Add(MenuAction("保存到已有联系人", () => SaveToExistingContact(call.Number), hasNumber));
                AddBlacklistAction(menu, [call]);
                AddDeleteAction(menu, CallLogsList, [call]);
                break;
            case ConversationSummary conversation:
                AddPinActions(menu, [conversation]);
                AddBlacklistAction(menu, [conversation]);
                AddDeleteAction(menu, ConversationListView, [conversation]);
                break;
            case ContactEntry contact:
                menu.Items.Add(MenuAction("编辑", () => EditContact(contact)));
                AddBlacklistAction(menu, [contact]);
                AddDeleteAction(menu, ContactsList, [contact]);
                break;
            default:
                return;
        }

        _rowMenu = menu;
        menu.Closed += (_, _) => _rowMenu = null;
        if (position is { } point) menu.ShowAt(anchor, new FlyoutShowOptions { Position = point });
        else menu.ShowAt(anchor);
    }

    private void AddPinActions(MenuFlyout menu, ConversationSummary[] conversations, ListView? batch = null)
    {
        void SetPinned(bool value)
        {
            _ctrl.Db.SetConversationsPinned(conversations.Select(conversation => conversation.PeerNumber), value);
            if (batch == _batchList) EndBatch();
            RefreshConversationsUi();
        }

        if (conversations.Any(conversation => !conversation.IsPinned))
            menu.Items.Add(MenuAction("置顶", () => SetPinned(true)));
        if (conversations.Any(conversation => conversation.IsPinned))
            menu.Items.Add(MenuAction("取消置顶", () => SetPinned(false)));
    }

    private void AddBlacklistAction(MenuFlyout menu, object[] entries, ListView? batch = null)
    {
        var peers = entries.SelectMany(entry => entry switch
        {
            CallLogEntry call when PhoneDatabase.IsPhoneNumber(call.Number) => [call.Number],
            ContactEntry contact => contact.PhoneNumbers.Where(PhoneDatabase.IsPhoneNumber),
            ConversationSummary conversation when conversation.PeerNumber != "未知号码" => [conversation.PeerNumber],
            _ => Enumerable.Empty<string>(),
        }).Where(peer => !string.IsNullOrWhiteSpace(peer)).DistinctBy(PhoneDatabase.NormalizePeer).ToArray();
        bool block = peers.Length == 0 || !peers.All(_ctrl.Db.IsPeerBlocked);
        menu.Items.Add(MenuAction(block ? "加入黑名单" : "移出黑名单", () => SetBlacklist(peers, block, batch), peers.Length > 0));
    }

    private async void SetBlacklist(string[] peers, bool block, ListView? batch)
    {
        if (block && !await ConfirmRecordAction("加入黑名单",
            $"屏蔽这 {peers.Length} 个号码或发件人之后的来电和信息？", "加入")) return;
        _ctrl.Db.SetPeersBlocked(peers, block);
        if (batch == _batchList) EndBatch();
    }

    private void AddDeleteAction(MenuFlyout menu, ListView list, object[] entries)
    {
        menu.Items.Add(new MenuFlyoutSeparator());
        menu.Items.Add(MenuAction("删除", () => DeleteRecords(list, entries)));
    }

    private async void DeleteRecords(ListView list, object[] entries)
    {
        string label = list == CallLogsList ? "通话记录" : list == ContactsList ? "联系人" : "信息会话";
        string message = list == CallLogsList
            ? $"确定删除选中 {entries.Length} 项的全部通话记录？"
            : $"确定删除这 {entries.Length} 项{label}？";
        if (!await ConfirmRecordAction("删除" + label, message, "删除")) return;

        if (list == CallLogsList)
        {
            _ctrl.Db.DeleteCallNumberHistory(entries.Cast<CallLogEntry>().Select(call => call.Id));
            RefreshCallLogsUi();
        }
        else if (list == ContactsList)
        {
            _ctrl.Db.DeleteContacts(entries.Cast<ContactEntry>().Select(contact => contact.Id));
            RefreshContactNames();
        }
        else
        {
            var peers = entries.Cast<ConversationSummary>().Select(conversation => conversation.PeerNumber).ToArray();
            _ctrl.Db.DeleteConversations(peers);
            if (_selectedPeer is not null && peers.Select(PhoneDatabase.NormalizePeer).Contains(PhoneDatabase.NormalizePeer(_selectedPeer)))
                CloseSmsThread();
            RefreshConversationsUi();
        }

        if (_batchList == list) EndBatch();
    }

    private async Task<bool> ConfirmRecordAction(string title, string message, string action)
    {
        var dialog = new ContentDialog
        {
            Title = title,
            Content = new TextBlock { Text = message, TextWrapping = TextWrapping.Wrap },
            PrimaryButtonText = action,
            CloseButtonText = "取消",
            XamlRoot = RootGrid.XamlRoot,
        };
        return await dialog.ShowAsync() == ContentDialogResult.Primary;
    }

    private async void OnManageBlacklistClick(object sender, RoutedEventArgs e)
    {
        var numberBox = new TextBox { PlaceholderText = "输入号码或发件人" };
        var addButton = new Button { Content = "添加", MinHeight = 36, IsEnabled = false };
        var input = new Grid { ColumnSpacing = 8 };
        input.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        input.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        input.Children.Add(numberBox);
        Grid.SetColumn(addButton, 1);
        input.Children.Add(addButton);

        var rows = new StackPanel { Spacing = 8 };
        var panel = new StackPanel { Spacing = 12 };
        panel.Children.Add(input);
        panel.Children.Add(new ScrollViewer { Content = rows, MaxHeight = 300 });
        void Refresh()
        {
            rows.Children.Clear();
            var peers = _ctrl.Db.GetBlockedPeers();
            if (peers.Count == 0) rows.Children.Add(new TextBlock { Text = "黑名单为空", Opacity = 0.72 });
            foreach (var peer in peers)
            {
                var row = new Grid { ColumnSpacing = 10 };
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                row.Children.Add(new TextBlock { Text = peer, TextWrapping = TextWrapping.Wrap, VerticalAlignment = VerticalAlignment.Center });
                var remove = new Button { Content = "解除", MinHeight = 36 };
                remove.Click += (_, _) => { _ctrl.Db.SetPeersBlocked([peer], false); Refresh(); };
                Grid.SetColumn(remove, 1);
                row.Children.Add(remove);
                rows.Children.Add(row);
            }
        }

        numberBox.TextChanged += (_, _) => addButton.IsEnabled = !string.IsNullOrWhiteSpace(numberBox.Text);
        addButton.Click += (_, _) =>
        {
            _ctrl.Db.SetPeersBlocked([numberBox.Text], true);
            numberBox.Text = "";
            Refresh();
        };
        Refresh();
        await new ContentDialog
        {
            Title = "黑名单",
            Content = panel,
            CloseButtonText = "完成",
            XamlRoot = RootGrid.XamlRoot,
        }.ShowAsync();
    }
}
