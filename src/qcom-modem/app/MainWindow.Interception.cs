using Microsoft.UI.Xaml;
namespace Modem.App;
public sealed partial class MainWindow
{
    private bool _blockedCalls;
    private bool _blockedSms;
    private void OnCallInterceptionClick(object sender, RoutedEventArgs e)
    {
        EndBatch();
        ClosePeerDetails();
        _blockedCalls = !_blockedCalls;
        BlockedCallsHeader.Visibility = _blockedCalls ? Visibility.Visible : Visibility.Collapsed;
        CallInterceptionButton.Visibility = _blockedCalls ? Visibility.Collapsed : Visibility.Visible;
        CallSearchBox.Text = "";
        RefreshCallLogsUi();
        AnimateEntrance(CallHistoryContent, x: _blockedCalls ? 12 : -12, y: 0);
    }
    private void OnSmsInterceptionClick(object sender, RoutedEventArgs e)
    {
        if (_sendingSms) return;
        CancelConversationPress();
        _conversationHeld = false;
        EndBatch();
        CloseSmsThread();
        SetSmsInterception(!_blockedSms);
        SmsSearchBox.Text = "";
        RefreshConversationsUi();
        AnimateEntrance(SmsListPane, x: _blockedSms ? 12 : -12, y: 0);
    }
    private void SetSmsInterception(bool blocked)
    {
        if (_blockedSms == blocked) return;
        _blockedSms = blocked;
        _renderedMessagesPeer = null;
        BlockedSmsHeader.Visibility = blocked ? Visibility.Visible : Visibility.Collapsed;
        SetSmsCompositionLayout();
    }
}
