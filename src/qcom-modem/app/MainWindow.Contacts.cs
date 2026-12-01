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
    private void OnContactItemClick(object sender, ItemClickEventArgs e) => ToggleRecordSelection(ContactsList, e.ClickedItem);

    private void RefreshContactNames()
    {
        RefreshContactsUi();
        RefreshCallLogsUi();
        RefreshConversationsUi();
        UpdateSmsThreadHeader();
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
            Background = (Brush)Application.Current.Resources["LayerFillColorDefaultBrush"],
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
            var call = new Button { Content = "拨号", CornerRadius = new CornerRadius(8) };
            call.Click += (_, _) => UseContactNumber(call, contact, async number => await DialWithSlotAsync(slot, number));
            var message = new Button { Content = "信息", CornerRadius = new CornerRadius(8) };
            message.Click += (_, _) => UseContactNumber(message, contact, number => OpenSmsWithPeer(number, slot));
            actions.Children.Add(call);
            actions.Children.Add(message);
            Grid.SetColumn(actions, 2);
            grid.Children.Add(actions);
        }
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

    private async void EditContact(ContactEntry? contact = null, string number = "")
    {
        var nameBox = new TextBox { Header = "姓名", Text = contact?.Name ?? "" };
        var numberBox = new TextBox { Header = "主要号码", Text = contact?.PhoneNumber ?? number };
        var extraBox = new TextBox
        {
            Header = "其他号码（每行一个）",
            Text = contact is null ? "" : string.Join(Environment.NewLine, contact.AdditionalNumbers),
            AcceptsReturn = true,
            MaxHeight = 120,
        };
        var slotBox = new ComboBox { Header = "首选卡槽", HorizontalAlignment = HorizontalAlignment.Stretch };
        slotBox.Items.Add("跟随活动卡槽");
        slotBox.Items.Add("SIM 1");
        slotBox.Items.Add("SIM 2");
        slotBox.SelectedIndex = Math.Clamp((contact?.PreferredSlot ?? -1) + 1, 0, 2);

        var panel = new StackPanel { Spacing = 10 };
        panel.Children.Add(nameBox);
        panel.Children.Add(numberBox);
        panel.Children.Add(extraBox);
        panel.Children.Add(slotBox);

        var dialog = new ContentDialog
        {
            Title = contact is null ? "新建联系人" : "编辑联系人",
            Content = new ScrollViewer { Content = panel, VerticalScrollBarVisibility = ScrollBarVisibility.Auto },
            PrimaryButtonText = "保存",
            CloseButtonText = "取消",
            XamlRoot = RootGrid.XamlRoot,
        };
        string[] ExtraNumbers() => extraBox.Text.Split(['\r', '\n'], StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries);
        void Validate() => dialog.IsPrimaryButtonEnabled = !string.IsNullOrWhiteSpace(nameBox.Text) &&
            PhoneDatabase.IsPhoneNumber(numberBox.Text) && ExtraNumbers().All(PhoneDatabase.IsPhoneNumber);
        nameBox.TextChanged += (_, _) => Validate();
        numberBox.TextChanged += (_, _) => Validate();
        extraBox.TextChanged += (_, _) => Validate();
        Validate();
        if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;

        _ctrl.Db.UpsertContact(new ContactEntry
        {
            Id = contact?.Id ?? 0,
            Name = nameBox.Text.Trim(),
            PhoneNumber = numberBox.Text.Trim(),
            AdditionalNumbers = ExtraNumbers(),
            PreferredSlot = slotBox.SelectedIndex - 1,
            Notes = contact?.Notes ?? "",
        });
        RefreshContactNames();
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
            XamlRoot = RootGrid.XamlRoot,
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
            await new ContentDialog
            {
                Title = "暂无联系人",
                Content = "可以使用「新建联系人」保存这个号码。",
                CloseButtonText = "确定",
                XamlRoot = RootGrid.XamlRoot,
            }.ShowAsync();
            return;
        }
        if (await dialog.ShowAsync() == ContentDialogResult.Primary &&
            matches.SelectedItem is ListViewItem { Tag: ContactEntry contact } && _ctrl.Db.AddContactNumber(contact.Id, number))
            RefreshContactNames();
    }
}
