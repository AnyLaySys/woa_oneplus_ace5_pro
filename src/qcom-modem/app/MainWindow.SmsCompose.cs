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
    private bool _composingSms;
    private readonly List<string> _smsRecipients = [];
    private int _smsSlot;
    private int _recipientSource = 2;
    private int _smsViewVersion;
    private static bool ValidSmsRecipient(string input)
    {
        if (!PhoneDatabase.IsPhoneNumber(input)) return false;
        string number = PhoneDatabase.NormalizePhoneNumber(input);
        return number.Length is > 0 and <= 31 && number.TrimStart('+').Length > 0 &&
            number.Skip(number[0] == '+' ? 1 : 0).All(c => c is >= '0' and <= '9');
    }
    private static bool ValidSmsRecipientInput(string input) => SplitPeerInput(input) is { Length: > 0 } numbers && numbers.All(ValidSmsRecipient);
    private void BeginSmsComposition()
    {
        EndBatch();
        CancelConversationPress();
        _conversationHeld = false;
        _smsViewVersion++;
        SetSmsInterception(false);
        _composingSms = true;
        _selectedPeer = _renderedMessagesPeer = null;
        _smsSlot = _ctrl.GetDefaultSlot();
        _smsRecipients.Clear();
        MessagesPanel.Children.Clear();
        SmsInputBox.Text = "";
        SmsComposerFeedback.Visibility = Visibility.Collapsed;
        SetSmsCompositionLayout();
        SmsSearchBox.Text = "";
        RenderSmsRecipientChips();
        RefreshConversationsUi();
        UpdateResponsiveLayout();
        UpdateSmsComposer();
        SmsSearchBox.Focus(FocusState.Programmatic);
        AnimateEntrance(SmsThreadPane, x: _compactCalls ? 0 : 16);
    }
    private void EndSmsComposition()
    {
        if (!_composingSms) return;
        _smsViewVersion++;
        _composingSms = false;
        _smsRecipients.Clear();
        SmsRecipientChips.Children.Clear();
        SetSmsCompositionLayout();
        SmsSearchBox.Text = "";
        SmsComposerFeedback.Visibility = Visibility.Collapsed;
        RefreshConversationsUi();
    }
    private void SetSmsCompositionLayout()
    {
        SmsSearchBox.PlaceholderText = _composingSms ? "收件人" : "搜索信息或号码";
        SmsRecipientSources.Visibility = SmsRecipientHeader.Visibility = _composingSms ? Visibility.Visible : Visibility.Collapsed;
        MessagesScroll.Visibility = _composingSms ? Visibility.Collapsed : Visibility.Visible;
        SmsThreadIdentity.Visibility = SmsThreadCallBtn.Visibility = SmsThreadEditBtn.Visibility = _composingSms ? Visibility.Collapsed : Visibility.Visible;
        SmsNewButton.Visibility = SmsListActionButton.Visibility = _blockedSms ? Visibility.Collapsed : Visibility.Visible;
        SmsListActionIcon.Symbol = _composingSms ? Symbol.Cancel : Symbol.BlockContact;
        string newLabel = _composingSms ? "添加收件人" : "新建信息";
        string actionLabel = _composingSms ? "取消新建信息" : "骚扰拦截";
        AutomationProperties.SetName(SmsNewButton, newLabel);
        AutomationProperties.SetName(SmsListActionButton, actionLabel);
        ToolTipService.SetToolTip(SmsNewButton, newLabel);
        ToolTipService.SetToolTip(SmsListActionButton, actionLabel);
        SmsSearchBox.IsEnabled = SmsNewButton.IsEnabled = SmsListActionButton.IsEnabled = ConversationListView.IsEnabled = !_sendingSms;
    }
    private void OnSmsListActionClick(object sender, RoutedEventArgs e)
    {
        if (_sendingSms) return;
        if (_composingSms) { EndSmsComposition(); CloseSmsThread(); }
        else OnSmsInterceptionClick(sender, e);
    }
    private void OnRecipientSourceClick(object sender, RoutedEventArgs e)
    {
        if (sender is not ToggleButton button || !int.TryParse(button.Tag?.ToString(), out int source)) return;
        _recipientSource = source;
        RenderSmsRecipientOptions();
    }
    private void RenderSmsRecipientOptions()
    {
        RecipientCallsTab.IsChecked = _recipientSource == 0;
        RecipientMessagesTab.IsChecked = _recipientSource == 1;
        RecipientContactsTab.IsChecked = _recipientSource == 2;
        string filter = SmsSearchBox.Text.Trim();
        var options = GetRecipientOptions(_recipientSource, filter).Where(option => ValidSmsRecipient(option.PeerNumber));
        PrepareRecordRefresh(ConversationListView);
        var items = options.Select(option => new ConversationItem(option,
            CreatePeerAvatar(option.PeerNumber, option.DisplayName, option.ContactId), recipient: true, query: filter)).ToArray();
        ReplaceRecordItems(ConversationListView, items);
        ConversationsEmpty.Text = filter.Length == 0 ? "暂无可添加的号码" : "没有匹配的号码";
        ConversationsEmpty.Visibility = items.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
        UpdateSmsComposer();
    }
    private bool CommitSmsRecipientInput()
    {
        if (_sendingSms) return false;
        if (string.IsNullOrWhiteSpace(SmsSearchBox.Text)) return true;
        string[] numbers = SplitPeerInput(SmsSearchBox.Text);
        if (numbers.Length == 0 || !numbers.All(ValidSmsRecipient))
        {
            ShowSmsComposerError("请输入有效的收件人号码，或从记录和联系人中选择");
            return false;
        }
        foreach (string number in numbers) AddSmsRecipient(number, clearInput: false);
        SmsSearchBox.Text = "";
        UpdateSmsComposer();
        return true;
    }
    private void AddSmsRecipient(string number, bool clearInput = true)
    {
        if (_sendingSms || !ValidSmsRecipient(number)) return;
        number = PhoneDatabase.NormalizePhoneNumber(number);
        if (!_smsRecipients.Contains(number)) _smsRecipients.Add(number);
        if (clearInput) SmsSearchBox.Text = "";
        SmsComposerFeedback.Visibility = Visibility.Collapsed;
        RenderSmsRecipientChips();
        UpdateSmsComposer();
    }
    private void RenderSmsRecipientChips()
    {
        SmsRecipientChips.Children.Clear();
        if (_smsRecipients.Count == 0)
        {
            SmsRecipientChips.Children.Add(new TextBlock { Text = "选择或输入收件人", Style = (Style)RootGrid.Resources["RecordDetailStyle"], VerticalAlignment = VerticalAlignment.Center });
            return;
        }
        foreach (string number in _smsRecipients)
        {
            string label = _ctrl.Db.GetContactName(number) ?? number;
            var chip = CreatePeerChip(number, label, "移除收件人", () =>
            {
                if (_sendingSms) return;
                _smsRecipients.Remove(number);
                RenderSmsRecipientChips();
                UpdateSmsComposer();
            });
            SmsRecipientChips.Children.Add(chip);
        }
    }
    private void OnRecipientKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (!_composingSms || e.Key != VirtualKey.Enter) return;
        e.Handled = true;
        if (CommitSmsRecipientInput()) SmsInputBox.Focus(FocusState.Programmatic);
    }
    private void ShowSmsComposerError(string error)
    {
        SmsComposerFeedback.Text = error;
        SmsComposerFeedback.Visibility = Visibility.Visible;
    }
    private async Task SendSmsCompositionAsync(int slot)
    {
        if (_sendingSms || string.IsNullOrWhiteSpace(SmsInputBox.Text)) return;
        if (_composingSms && !CommitSmsRecipientInput()) return;
        string[] recipients = _composingSms ? _smsRecipients.ToArray() : _selectedPeer is { } peer && ValidSmsRecipient(peer) ? [PhoneDatabase.NormalizePhoneNumber(peer)] : [];
        if (recipients.Length == 0) { ShowSmsComposerError("请添加收件人"); return; }
        if (_ctrl.GetSim(slot) is not { Present: true, Ready: true }) { ShowSmsComposerError($"SIM {slot + 1} 尚未就绪"); return; }
        string text = SmsInputBox.Text;
        int version = _smsViewVersion;
        bool composing = _composingSms;
        _smsSlot = slot;
        _sendingSms = true;
        SmsComposerFeedback.Visibility = Visibility.Collapsed;
        UpdateSmsComposer();
        var failed = new List<string>();
        string? error = null;
        try
        {
            foreach (string recipient in recipients)
            {
                var result = await _ctrl.SendSmsAsync(slot, recipient, text);
                if (!result.Ok) { failed.Add(recipient); error ??= result.Error ?? "发送失败"; }
            }
            if (version != _smsViewVersion) return;
            if (failed.Count == 0)
            {
                SmsInputBox.Text = "";
                if (composing) OpenSmsWithPeer(recipients[^1], slot, navigate: false);
            }
            else
            {
                if (composing)
                {
                    _smsRecipients.Clear();
                    _smsRecipients.AddRange(failed);
                    RenderSmsRecipientChips();
                }
                ShowSmsComposerError(failed.Count < recipients.Length ? $"{failed.Count} 个收件人发送失败，可重试：{error}" : $"发送失败：{error}");
            }
        }
        finally
        {
            _sendingSms = false;
            SmsSearchBox.IsEnabled = SmsNewButton.IsEnabled = SmsListActionButton.IsEnabled = ConversationListView.IsEnabled = true;
            UpdateSmsComposer();
            RefreshConversationsUi();
        }
    }
}
