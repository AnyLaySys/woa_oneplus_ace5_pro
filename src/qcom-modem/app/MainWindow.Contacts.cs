using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Modem.Core.Models;
using Modem.Core.Storage;
namespace Modem.App;
public sealed partial class MainWindow
{
    private void OnContactSearchChanged(object sender, TextChangedEventArgs e) => RefreshContactsUi();
    private void OnAddContactClick(object sender, RoutedEventArgs e) => EditContact();
    private async void OnContactItemClick(object sender, ItemClickEventArgs e)
    {
        await ActivateCallRecordAsync(ContactsList, e.ClickedItem);
    }
    private void RefreshContactNames()
    {
        PeerAvatar.Invalidate();
        RefreshContactsUi();
        RefreshCallLogsUi();
        RefreshConversationsUi();
        UpdateSmsThreadHeader();
        RefreshPeerDetails();
    }
    private void RefreshContactsUi()
    {
        bool selecting = _batchList == ContactsList;
        string query = ContactSearchBox.Text;
        var contacts = _ctrl.Db.GetContacts(query);
        ContactsEmpty.Text = string.IsNullOrWhiteSpace(query) ? "暂无联系人" : "没有匹配的联系人";
        ContactsEmpty.Visibility = contacts.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        ReplaceRecordItems(ContactsList, contacts.Select(contact => new ContactItem(contact, selecting,
            IsRecordSelected(ContactsList, contact), PeerAvatar.Create(contact.PhoneNumber, contact.Name, contact.Id), query)).ToArray());
    }
    private void OnContactCallClick(object sender, RoutedEventArgs e)
    {
        if (sender is not Button { Tag: ContactEntry contact } button) return;
        int slot = contact.PreferredSlot >= 0 ? contact.PreferredSlot : _ctrl.GetDefaultSlot();
        UseContactNumber(button, contact, async number => await DialWithSlotAsync(slot, number));
    }
    private void OnContactSmsClick(object sender, RoutedEventArgs e)
    {
        if (sender is not Button { Tag: ContactEntry contact } button) return;
        int slot = contact.PreferredSlot >= 0 ? contact.PreferredSlot : _ctrl.GetDefaultSlot();
        UseContactNumber(button, contact, number => OpenSmsWithPeer(number, slot));
    }
    private static void UseContactNumber(Button button, ContactEntry contact, Action<string> action)
    {
        if (contact.AdditionalNumbers.Count == 0)
        {
            action(contact.PhoneNumber);
            return;
        }
        var menu = new MenuFlyout();
        foreach (string number in contact.PhoneNumbers)
            menu.Items.Add(MenuAction(number, () => action(number)));
        menu.ShowAt(button);
    }
    private ContactEntry? _editedContact;
    private void EditContact(ContactEntry? contact = null, string number = "")
    {
        if (_callScreenShown) return;
        ClosePeerDetails();
        EndBatch();
        SelectTopTab(CallsTab);
        SettleCallPage(true);
        _editedContact = contact;
        ContactEditorHeading.Text = contact is null ? "新建联系人" : "编辑联系人";
        ContactNameBox.Text = contact?.Name ?? "";
        ContactNumberBox.Text = contact?.PhoneNumber ?? number;
        ContactExtraNumbersBox.Text = contact is null ? "" : string.Join(Environment.NewLine, contact.AdditionalNumbers);
        ContactSlotPicker.SelectedIndex = Math.Clamp((contact?.PreferredSlot ?? -1) + 1, 0, 2);
        ContactEditorPane.Visibility = Visibility.Visible;
        UpdateContactEditor();
        UpdatePeerDetailsLayout();
        AnimateEntrance(ContactEditorPane, x: _compactCalls ? 0 : 12);
        ContactNameBox.Focus(FocusState.Programmatic);
    }
    private string[] ContactExtraNumbers() => ContactExtraNumbersBox.Text.Split(['\r', '\n'], StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries);
    private void OnContactEditorChanged(object sender, TextChangedEventArgs e)
    {
        if (ContactEditorPane?.Visibility == Visibility.Visible) UpdateContactEditor();
    }
    private void UpdateContactEditor()
    {
        ContactSaveButton.IsEnabled = !string.IsNullOrWhiteSpace(ContactNameBox.Text) &&
            PhoneDatabase.IsPhoneNumber(ContactNumberBox.Text) && ContactExtraNumbers().All(PhoneDatabase.IsPhoneNumber);
        ContactEditorAvatar.Content = CreatePeerAvatar(ContactNumberBox.Text, ContactNameBox.Text, _editedContact?.Id ?? 0, 64);
    }
    private void OnSaveContactClick(object sender, RoutedEventArgs e)
    {
        if (!ContactSaveButton.IsEnabled) return;
        var contact = new ContactEntry
        {
            Id = _editedContact?.Id ?? 0,
            Name = ContactNameBox.Text.Trim(),
            PhoneNumber = ContactNumberBox.Text.Trim(),
            AdditionalNumbers = ContactExtraNumbers(),
            PreferredSlot = ContactSlotPicker.SelectedIndex - 1,
            Notes = _editedContact?.Notes ?? "",
        };
        long id = _ctrl.Db.UpsertContact(contact);
        CloseContactEditor();
        RefreshContactNames();
        OpenPeerDetails(contact.PhoneNumber, id);
    }
    private void OnCancelContactEditClick(object sender, RoutedEventArgs e)
    {
        CloseContactEditor();
        AnimateEntrance(ContactListPane, x: _compactCalls ? 0 : -8);
    }
    private void CloseContactEditor()
    {
        if (ContactEditorPane.Visibility != Visibility.Visible) return;
        StopElementAnimation(ContactEditorPane);
        ContactEditorPane.Visibility = Visibility.Collapsed;
        ContactEditorAvatar.Content = null;
        _editedContact = null;
        UpdatePeerDetailsLayout();
    }
    private async void SaveToExistingContact(string number)
    {
        var search = new TextBox { PlaceholderText = "搜索联系人" };
        var matches = new ListView { MaxHeight = 250 };
        var panel = new StackPanel { Spacing = 8 };
        panel.Children.Add(search);
        panel.Children.Add(matches);
        var dialog = new ContentDialog
        {
            Title = "保存到已有联系人",
            Content = panel,
            PrimaryButtonText = "保存",
            IsPrimaryButtonEnabled = false,
            CloseButtonText = "取消",
        };
        void Refresh()
        {
            matches.ItemsSource = _ctrl.Db.GetContacts(search.Text).Select(contact => new ListViewItem
            {
                Tag = contact,
                Content = $"{contact.Name} · {contact.PhoneNumber}",
            }).ToArray();
        }
        search.TextChanged += (_, _) => Refresh();
        matches.SelectionChanged += (_, _) => dialog.IsPrimaryButtonEnabled = matches.SelectedItem is not null;
        Refresh();
        if (matches.Items.Count == 0)
        {
            await ShowDialogAsync(new ContentDialog
            {
                Title = "暂无联系人",
                Content = "可以使用「新建联系人」保存这个号码。",
                CloseButtonText = "确定",
            });
            return;
        }
        if (await ShowDialogAsync(dialog) == ContentDialogResult.Primary &&
            matches.SelectedItem is ListViewItem { Tag: ContactEntry contact } && _ctrl.Db.AddContactNumber(contact.Id, number))
            RefreshContactNames();
    }
}
