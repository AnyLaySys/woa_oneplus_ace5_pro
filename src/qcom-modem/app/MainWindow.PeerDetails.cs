using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Modem.App.Services;
using Modem.Core.Models;
using Modem.Core.Storage;
using Windows.Media.Core;
using Windows.Media.Playback;
using Windows.Storage;
namespace Modem.App;
public sealed partial class MainWindow
{
    private string? _peerDetailsNumber;
    private long _peerDetailsContactId;
    private bool _peerDetailsBlocked;
    private bool _refreshingPeerDetails;
    private bool _dialerOpenBeforeDetails;
    private MediaPlayer? _peerPlayback;
    private int _peerPlaybackVersion;
    private void OnCallPropertiesClick(object sender, RoutedEventArgs e)
    {
        if (sender is Button { Tag: CallLogEntry call }) OpenPeerDetails(call.Number, call.ContactId, call.IsBlocked);
    }
    private void OpenPeerDetails(string number, long contactId = 0, bool blocked = false)
    {
        if (_callScreenShown) return;
        CloseContactEditor();
        if (_peerDetailsNumber is null) _dialerOpenBeforeDetails = _dialerOpen;
        EndBatch();
        StopPeerRecording();
        CallRecordingNotice.IsOpen = false;
        _peerDetailsNumber = number;
        _peerDetailsContactId = contactId;
        _peerDetailsBlocked = blocked;
        var host = _contactsShown ? ContactDetailsHost : DialerHost;
        if (VisualTreeHelper.GetParent(PeerDetailsPane) is Grid previous && previous != host)
        {
            previous.Children.Remove(PeerDetailsPane);
            host.Children.Add(PeerDetailsPane);
        }
        if (!_contactsShown) _dialerOpen = true;
        PeerDetailsPane.Visibility = Visibility.Visible;
        RefreshPeerDetails();
        UpdateDialerLayout();
        AnimateEntrance(PeerDetailsPane, x: _compactCalls ? 0 : 12);
    }
    private void RefreshPeerDetails()
    {
        if (_peerDetailsNumber is not { } number || _refreshingPeerDetails) return;
        _refreshingPeerDetails = true;
        try
        {
            string normalized = PhoneDatabase.NormalizePhoneNumber(number);
            var contact = _ctrl.Db.GetContacts().FirstOrDefault(contact => _peerDetailsContactId > 0
                ? contact.Id == _peerDetailsContactId
                : contact.PhoneNumbers.Any(phone => PhoneDatabase.NormalizePhoneNumber(phone) == normalized));
            _peerDetailsContactId = contact?.Id ?? 0;
            string name = contact?.Name ?? number;
            PeerDetailsName.Text = string.IsNullOrWhiteSpace(name) ? "未知号码" : name;
            PeerDetailsAvatar.Content = CreatePeerAvatar(number, name, _peerDetailsContactId, 64);
            var numbers = contact?.PhoneNumbers.ToArray() ?? [number];
            PeerNumberPicker.ItemsSource = numbers;
            PeerNumberPicker.SelectedItem = numbers.FirstOrDefault(phone => PhoneDatabase.NormalizePhoneNumber(phone) == normalized) ?? numbers[0];
            _peerDetailsNumber = (string)PeerNumberPicker.SelectedItem;
            PeerDetailsNotes.Text = contact?.Notes ?? "";
            PeerDetailsNotes.Visibility = PeerDetailsNotes.Text.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
            PeerEditButton.SetValue(Microsoft.UI.Xaml.Automation.AutomationProperties.NameProperty,
                contact is null ? "保存为联系人" : "编辑联系人");
            RenderPeerHistory();
        }
        finally { _refreshingPeerDetails = false; }
    }
    private void OnPeerNumberChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_refreshingPeerDetails || PeerNumberPicker.SelectedItem is not string number || number == _peerDetailsNumber) return;
        StopPeerRecording();
        _peerDetailsNumber = number;
        RenderPeerHistory();
    }
    private void RenderPeerHistory()
    {
        if (_peerDetailsNumber is not { } number) return;
        PeerDetailsRegion.Text = GetCallRegion(number);
        var history = _ctrl.Db.GetCallLogs(limit: -1, number: number, blocked: _peerDetailsBlocked);
        var recordings = CallRecordingCatalog.Match(history, _ctrl.Db.GetCallRecordings(number), CallRecordingService.DirectoryPath);
        PeerCallList.ItemsSource = history.Select(call => new CallHistoryItem(call, false, GetCallRegion)
        {
            Recordings = recordings.TryGetValue(call.Id, out var files) ? files : []
        }).ToArray();
        PeerHistoryHeading.Text = $"通话记录 · {history.Count}";
        PeerHistoryEmpty.Visibility = history.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    }
    private void UpdatePeerDetailsLayout()
    {
        bool contact = _peerDetailsNumber is not null && VisualTreeHelper.GetParent(PeerDetailsPane) == ContactDetailsHost;
        bool dialer = _peerDetailsNumber is not null && !contact;
        DialerPane.Visibility = dialer ? Visibility.Collapsed : Visibility.Visible;
        bool contactPane = contact || ContactEditorPane.Visibility == Visibility.Visible;
        ContactDetailsHost.Width = contactPane && !_compactCalls ? Math.Max(0, (CallPageWidth - DialerGap) / 2 + DialerGap) : contactPane ? double.NaN : 0;
        Grid.SetColumn(ContactDetailsHost, _compactCalls ? 0 : 1);
        ContactListPane.Visibility = contactPane && _compactCalls ? Visibility.Collapsed : Visibility.Visible;
        ContactEditorPane.Margin = new Thickness(_compactCalls ? 0 : DialerGap, 0, 0, 0);
        PeerDetailsPane.Margin = contact ? new Thickness(_compactCalls ? 0 : DialerGap, 0, 0, 0) : DialerPane.Margin;
    }
    private void OnClosePeerDetailsClick(object sender, RoutedEventArgs e) => ClosePeerDetails();
    private void ClosePeerDetails()
    {
        if (_peerDetailsNumber is null) return;
        StopPeerRecording();
        StopElementAnimation(PeerDetailsPane);
        _peerDetailsNumber = null;
        _peerDetailsContactId = 0;
        _dialerOpen = _dialerOpenBeforeDetails;
        PeerDetailsPane.Visibility = Visibility.Collapsed;
        PeerCallList.ItemsSource = null;
        PeerDetailsAvatar.Content = null;
        UpdateDialerLayout();
        AnimateEntrance(_contactsShown ? ContactListPane : DialerPane, x: _compactCalls ? 0 : -8);
    }
    private void OnEditPeerContactClick(object sender, RoutedEventArgs e)
    {
        if (_peerDetailsNumber is { } number)
            EditContact(_ctrl.Db.GetContacts().FirstOrDefault(contact => contact.Id == _peerDetailsContactId), number);
    }
    private async void OnPeerDialClick(object sender, RoutedEventArgs e)
    {
        if (_peerDetailsNumber is not { } number) return;
        var contact = _ctrl.Db.GetContacts().FirstOrDefault(contact => contact.Id == _peerDetailsContactId);
        int slot = contact is { PreferredSlot: >= 0 } ? contact.PreferredSlot : _ctrl.GetDefaultSlot();
        ClosePeerDetails();
        SelectTopTab(CallsTab);
        LoadDialNumber(number);
        await DialWithSlotAsync(slot, number);
    }
    private void OnPeerSmsClick(object sender, RoutedEventArgs e)
    {
        if (_peerDetailsNumber is not { } number) return;
        var contact = _ctrl.Db.GetContacts().FirstOrDefault(contact => contact.Id == _peerDetailsContactId);
        OpenSmsWithPeer(number, contact is { PreferredSlot: >= 0 } ? contact.PreferredSlot : _ctrl.GetDefaultSlot());
    }
    private async void OnPlayPeerRecordingClick(object sender, RoutedEventArgs e)
    {
        if (sender is not Button { Tag: CallHistoryItem item }) return;
        if (item.Recordings.Count == 1) { await PlayPeerRecordingAsync(item.Recordings[0]); return; }
        var menu = new MenuFlyout();
        for (int i = 0; i < item.Recordings.Count; i++)
        {
            string path = item.Recordings[i];
            menu.Items.Add(MenuAction($"录音 {i + 1}", async () => await PlayPeerRecordingAsync(path)));
        }
        menu.ShowAt((Button)sender);
    }
    private async Task PlayPeerRecordingAsync(string path)
    {
        int version = ++_peerPlaybackVersion;
        try
        {
            var file = await StorageFile.GetFileFromPathAsync(path);
            if (version != _peerPlaybackVersion || _peerDetailsNumber is null) return;
            if (_peerPlayback is null)
            {
                _peerPlayback = new MediaPlayer();
                _peerPlayback.MediaFailed += (_, _) => DispatcherQueue.TryEnqueue(() =>
                {
                    PeerPlaybackError.Text = "录音无法播放，文件可能已损坏";
                    PeerPlaybackError.Visibility = _peerDetailsNumber is null ? Visibility.Collapsed : Visibility.Visible;
                });
                PeerRecordingPlayer.SetMediaPlayer(_peerPlayback);
            }
            _peerPlayback.Source = MediaSource.CreateFromStorageFile(file);
            PeerPlaybackError.Visibility = Visibility.Collapsed;
            PeerRecordingPlayer.Visibility = Visibility.Visible;
            _peerPlayback.Play();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Runtime.InteropServices.COMException)
        {
            if (version != _peerPlaybackVersion || _peerDetailsNumber is null) return;
            PeerPlaybackError.Text = "录音无法播放，文件可能已移动或删除";
            PeerPlaybackError.Visibility = Visibility.Visible;
            RenderPeerHistory();
        }
    }
    private void StopPeerRecording()
    {
        _peerPlaybackVersion++;
        _peerPlayback?.Pause();
        if (_peerPlayback is not null) _peerPlayback.Source = null;
        PeerRecordingPlayer.Visibility = PeerPlaybackError.Visibility = Visibility.Collapsed;
    }
    private bool IsInsidePeerDetails(DependencyObject? element)
    {
        for (; element is not null; element = VisualTreeHelper.GetParent(element))
            if (element == PeerDetailsPane || element == ContactEditorPane) return true;
        return false;
    }
}
