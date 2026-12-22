using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Modem.Core.Models;
using Modem.Core.Storage;
using Windows.System;
namespace Modem.App;
public sealed partial class MainWindow
{
    private bool _addingBlockedPeers;
    private int _blacklistSource = 2;
    private readonly List<string> _pendingBlockedPeers = [];
    private void OnManageBlacklistClick(object sender, RoutedEventArgs e)
    {
        EndBatch();
        SetBlacklistAdding(false);
        CrossFadePanels(SettingsOverview, BlacklistPane);
    }
    private void OnBlacklistBackClick(object sender, RoutedEventArgs e)
    {
        if (_addingBlockedPeers) { SetBlacklistAdding(false); return; }
        CrossFadePanels(BlacklistPane, SettingsOverview);
    }
    private void SetBlacklistAdding(bool adding)
    {
        _addingBlockedPeers = adding;
        _pendingBlockedPeers.Clear();
        BlacklistSearchBox.Text = "";
        BlacklistHeading.Text = adding ? "添加黑名单" : "黑名单";
        BlacklistSources.Visibility = BlacklistChipScroll.Visibility = adding ? Visibility.Visible : Visibility.Collapsed;
        BlacklistAddIcon.Symbol = adding ? Symbol.Accept : Symbol.Add;
        string label = adding ? "确认添加" : "添加黑名单";
        AutomationProperties.SetName(BlacklistAddButton, label);
        ToolTipService.SetToolTip(BlacklistAddButton, label);
        RenderBlacklistChips();
        RenderBlacklist();
        if (adding) { BlacklistSearchBox.Focus(FocusState.Programmatic); AnimateEntrance(BlacklistSources, y: 4); }
    }
    private void OnBlacklistAddClick(object sender, RoutedEventArgs e)
    {
        if (!_addingBlockedPeers) { SetBlacklistAdding(true); return; }
        var peers = SplitPeerInput(BlacklistSearchBox.Text);
        if (!peers.All(ValidBlockedPeer)) return;
        foreach (string peer in peers) AddPendingBlockedPeer(peer);
        if (_pendingBlockedPeers.Count == 0) return;
        _ctrl.Db.SetPeersBlocked(_pendingBlockedPeers, true);
        SetBlacklistAdding(false);
    }
    private void OnBlacklistKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (!_addingBlockedPeers || e.Key != VirtualKey.Enter) return;
        e.Handled = true;
        var peers = SplitPeerInput(BlacklistSearchBox.Text);
        if (!peers.All(ValidBlockedPeer)) return;
        foreach (string peer in peers) AddPendingBlockedPeer(peer);
        BlacklistSearchBox.Text = "";
        RenderBlacklistChips();
        RenderBlacklist();
    }
    private void OnBlacklistSearchChanged(object sender, TextChangedEventArgs e)
    {
        if (BlacklistList is not null) RenderBlacklist();
    }
    private void OnBlacklistSourceClick(object sender, RoutedEventArgs e)
    {
        if (sender is not ToggleButton button || !int.TryParse(button.Tag?.ToString(), out int source)) return;
        _blacklistSource = source;
        RenderBlacklist();
    }
    private void OnBlacklistItemClick(object sender, ItemClickEventArgs e)
    {
        if (!_addingBlockedPeers || e.ClickedItem is not ConversationItem item) return;
        AddPendingBlockedPeer(item.Conversation.PeerNumber);
        BlacklistSearchBox.Text = "";
        RenderBlacklistChips();
        RenderBlacklist();
    }
    private static bool ValidBlockedPeer(string peer) => !string.IsNullOrWhiteSpace(peer) && peer.Trim() != "未知号码" &&
        (!peer.Contains('*') || PhoneDatabase.IsBlockedPrefix(PhoneDatabase.NormalizePhoneNumber(peer)) && PhoneDatabase.IsPhoneNumber(peer));
    private void AddPendingBlockedPeer(string peer)
    {
        peer = peer.Trim();
        if (!ValidBlockedPeer(peer) || _ctrl.Db.IsPeerBlocked(peer)) return;
        if (PhoneDatabase.IsPhoneNumber(peer)) peer = PhoneDatabase.NormalizePhoneNumber(peer);
        if (!_pendingBlockedPeers.Any(value => PhoneDatabase.NormalizePeer(value) == PhoneDatabase.NormalizePeer(peer)))
            _pendingBlockedPeers.Add(peer);
    }
    private void RenderBlacklistChips()
    {
        BlacklistChips.Children.Clear();
        foreach (string peer in _pendingBlockedPeers)
            BlacklistChips.Children.Add(CreatePeerChip(peer, _ctrl.Db.GetContactName(peer) ?? peer, "移除待添加号码", () =>
            {
                _pendingBlockedPeers.Remove(peer);
                RenderBlacklistChips();
                RenderBlacklist();
            }));
    }
    private void RenderBlacklist()
    {
        string filter = BlacklistSearchBox.Text.Trim();
        BlacklistCallsTab.IsChecked = _blacklistSource == 0;
        BlacklistMessagesTab.IsChecked = _blacklistSource == 1;
        BlacklistContactsTab.IsChecked = _blacklistSource == 2;
        BlacklistAddButton.IsEnabled = !_addingBlockedPeers || (filter.Length == 0 ? _pendingBlockedPeers.Count > 0 : SplitPeerInput(filter) is { Length: > 0 } peers && peers.All(ValidBlockedPeer));
        if (_addingBlockedPeers)
        {
            BlacklistList.ItemTemplate = (DataTemplate)RootGrid.Resources["ConversationRowTemplate"];
            BlacklistList.ItemsSource = GetRecipientOptions(_blacklistSource, filter)
                .Where(option => !_ctrl.Db.IsPeerBlocked(option.PeerNumber) && !_pendingBlockedPeers.Any(peer =>
                    PhoneDatabase.NormalizePeer(peer) == PhoneDatabase.NormalizePeer(option.PeerNumber)))
                .Select(option => new ConversationItem(option, false, false,
                    PeerAvatar.Create(option.PeerNumber, option.DisplayName, option.ContactId), recipient: true, query: filter)).ToArray();
        }
        else
        {
            BlacklistList.ItemTemplate = (DataTemplate)RootGrid.Resources["BlockedPeerRowTemplate"];
            BlacklistList.ItemsSource = _ctrl.Db.GetBlockedPeers()
                .Select(peer => (Peer: peer, Name: _ctrl.Db.GetContactName(peer) ?? peer))
                .Where(item => item.Peer.Contains(filter, StringComparison.OrdinalIgnoreCase) ||
                    item.Name.Contains(filter, StringComparison.OrdinalIgnoreCase))
                .Select(item => new BlockedPeerItem(item.Peer, item.Name, PeerAvatar.Create(item.Peer, item.Name, 0), filter)).ToArray();
        }
        BlacklistEmpty.Text = filter.Length > 0 ? "没有匹配的号码或发件人" : _addingBlockedPeers ? "暂无可添加的号码" : "黑名单为空";
        BlacklistEmpty.Visibility = BlacklistList.Items.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    }
    private void OnRemoveBlockedPeerClick(object sender, RoutedEventArgs e)
    {
        if (sender is not Button { Tag: string peer }) return;
        _ctrl.Db.SetPeersBlocked(new[] { peer }, false);
        RenderBlacklist();
    }
}
