using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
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
        RefreshContactsUi();
        RefreshCallLogsUi();
        RefreshConversationsUi();
        UpdateSmsThreadHeader();
        RefreshPeerDetails();
    }
    private void RefreshContactsUi()
    {
        PrepareRecordRefresh(ContactsList);
        var contacts = _ctrl.Db.GetContacts(ContactSearchBox.Text);
        ContactsEmpty.Text = string.IsNullOrWhiteSpace(ContactSearchBox.Text) ? "暂无联系人" : "没有匹配的联系人";
        ContactsEmpty.Visibility = contacts.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        ReplaceRecordItems(ContactsList, contacts.Select(CreateContactRow).ToArray());
    }
    private Border CreateContactRow(ContactEntry contact)
    {
        var card = new Border
        {
            Tag = contact,
            CornerRadius = new CornerRadius(10),
            Padding = new Thickness(12, 10, 12, 10),
            Style = (Style)Application.Current.Resources["ContactSurfaceStyle"],
        };
        card.ContextRequested += OnRecordContextRequested;
        var grid = new Grid { ColumnSpacing = 8 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(44) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.Children.Add(CreateRecordMarker(ContactsList, contact, contact.PhoneNumber, contact.Name, contact.Id));
        string pref = contact.PreferredSlot switch { 0 => " · 默认 SIM1", 1 => " · 默认 SIM2", _ => "" };
        var left = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        left.Children.Add(new TextBlock { Text = contact.Name, FontSize = 15, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis });
        left.Children.Add(new TextBlock
        {
            Text = string.Join(" · ", contact.PhoneNumbers) + pref,
            FontSize = 12,
            Opacity = 0.72,
            TextWrapping = TextWrapping.Wrap,
        });
        Grid.SetColumn(left, 1);
        grid.Children.Add(left);
        if (_batchList != ContactsList)
        {
            int slot = contact.PreferredSlot >= 0 ? contact.PreferredSlot : _ctrl.GetDefaultSlot();
            var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, VerticalAlignment = VerticalAlignment.Center };
            var call = CreateRecordIconButton(Symbol.Phone, "拨号");
            call.Click += (_, _) => UseContactNumber(call, contact, async number => await DialWithSlotAsync(slot, number));
            var message = CreateRecordIconButton(Symbol.Message, "发信息");
            message.Click += (_, _) => UseContactNumber(message, contact, number => OpenSmsWithPeer(number, slot));
            actions.Children.Add(call);
            actions.Children.Add(message);
            Grid.SetColumn(actions, 2);
            grid.Children.Add(actions);
        }
        HighlightText(grid, ContactSearchBox.Text);
        card.Child = grid;
        return card;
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
