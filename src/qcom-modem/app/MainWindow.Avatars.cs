using System.Globalization;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using Microsoft.UI;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Modem.Core.Storage;
using Windows.Graphics.Imaging;
using Windows.Storage.Pickers;
using Windows.Storage.Streams;
using Windows.UI;
using WinRT.Interop;
namespace Modem.App;
public sealed partial class MainWindow
{
    private static readonly Color[] AvatarColors =
    [
        Color.FromArgb(255, 39, 97, 149), Color.FromArgb(255, 93, 73, 157),
        Color.FromArgb(255, 36, 113, 103), Color.FromArgb(255, 149, 65, 102),
        Color.FromArgb(255, 146, 76, 39), Color.FromArgb(255, 57, 104, 74),
        Color.FromArgb(255, 149, 58, 72), Color.FromArgb(255, 65, 89, 142),
    ];
    private bool _avatarPickerOpen;
    private FrameworkElement CreateRecordMarker(ListView list, object entry, string peer, string name, long contactId, int unreadCount = 0)
    {
        if (_batchList == list) return CreateRecordCheck(entry, name);
        var avatar = CreatePeerAvatar(peer, name, contactId);
        var button = new Button
        {
            Width = 44,
            Height = 44,
            CornerRadius = new CornerRadius(22),
            Padding = new Thickness(0),
            BorderThickness = new Thickness(0),
            Background = new SolidColorBrush(Colors.Transparent),
            HorizontalContentAlignment = HorizontalAlignment.Center,
            VerticalContentAlignment = VerticalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Content = avatar,
        };
        AutomationProperties.SetName(button, "更换头像 " + name);
        ToolTipService.SetToolTip(button, "更换头像");
        button.Click += async (_, _) =>
        {
            if (list != ConversationListView || !_conversationHeld) await PickAvatarAsync(peer, contactId);
        };
        if (unreadCount <= 0) return button;
        string count = unreadCount.ToString(CultureInfo.CurrentCulture);
        double size = Math.Max(20, 6 * count.Length + 8);
        var badge = new Border
        {
            Width = size,
            Height = size,
            CornerRadius = new CornerRadius(size / 2),
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Top,
            Style = (Style)Application.Current.Resources["AvatarBadgeStyle"],
            BorderThickness = new Thickness(1),
            IsHitTestVisible = false,
            Child = new TextBlock
            {
                Text = count,
                FontSize = 10,
                FontWeight = FontWeights.Bold,
                Foreground = new SolidColorBrush(Colors.White),
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center,
            },
        };
        AutomationProperties.SetHelpText(button, $"{unreadCount} 条未读信息");
        return new Grid { Width = 44, Height = 44, Children = { button, badge } };
    }
    private Border CreatePeerAvatar(string peer, string name, long contactId, double size = 40)
    {
        string initial = contactId > 0 && !string.IsNullOrWhiteSpace(name) ? name.Trim() :
            PhoneDatabase.IsPhoneNumber(peer) || string.IsNullOrWhiteSpace(peer) ? "1" : peer.Trim();
        string identity = contactId > 0 ? $"contact:{contactId}" : PhoneDatabase.NormalizePeer(peer);
        int colorIndex = SHA256.HashData(Encoding.UTF8.GetBytes(identity))[0] % AvatarColors.Length;
        var character = new TextBlock
        {
            Text = StringInfo.GetNextTextElement(initial),
            FontSize = size * 0.45,
            TextAlignment = TextAlignment.Center,
            TextLineBounds = TextLineBounds.Tight,
            OpticalMarginAlignment = OpticalMarginAlignment.TrimSideBearings,
            IsTextScaleFactorEnabled = false,
            FontWeight = FontWeights.SemiBold,
            Foreground = new SolidColorBrush(Colors.White),
            HorizontalAlignment = HorizontalAlignment.Stretch,
            VerticalAlignment = VerticalAlignment.Center,
        };
        var avatar = new Border
        {
            Width = size,
            Height = size,
            CornerRadius = new CornerRadius(size / 2),
            Background = new SolidColorBrush(AvatarColors[colorIndex]),
            Child = character,
        };
        avatar.Loaded += LoadAvatar;
        return avatar;
        async void LoadAvatar(object sender, RoutedEventArgs e)
        {
            avatar.Loaded -= LoadAvatar;
            if (_ctrl.Db.GetAvatar(peer, contactId) is not { } bytes) return;
            try
            {
                using var stream = new MemoryStream(bytes).AsRandomAccessStream();
                var image = new BitmapImage();
                await image.SetSourceAsync(stream);
                avatar.Background = new ImageBrush { ImageSource = image, Stretch = Stretch.UniformToFill };
                character.Visibility = Visibility.Collapsed;
            }
            catch (Exception ex) when (ex is COMException or ArgumentException or IOException) { }
        }
    }
    private async Task PickAvatarAsync(string peer, long contactId)
    {
        if (_avatarPickerOpen) return;
        _avatarPickerOpen = true;
        try
        {
            var picker = new FileOpenPicker { SuggestedStartLocation = PickerLocationId.PicturesLibrary };
            foreach (var extension in new[] { ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".webp" })
                picker.FileTypeFilter.Add(extension);
            InitializeWithWindow.Initialize(picker, _hwnd);
            if (await picker.PickSingleFileAsync() is not { } file) return;
            using var input = await file.OpenReadAsync();
            var decoder = await BitmapDecoder.CreateAsync(input);
            double scale = Math.Min(1, 256.0 / Math.Max(decoder.PixelWidth, decoder.PixelHeight));
            var transform = new BitmapTransform
            {
                ScaledWidth = Math.Max(1u, (uint)Math.Round(decoder.PixelWidth * scale)),
                ScaledHeight = Math.Max(1u, (uint)Math.Round(decoder.PixelHeight * scale)),
            };
            using var bitmap = await decoder.GetSoftwareBitmapAsync(BitmapPixelFormat.Rgba8,
                BitmapAlphaMode.Straight, transform, ExifOrientationMode.RespectExifOrientation,
                ColorManagementMode.ColorManageToSRgb);
            using var output = new InMemoryRandomAccessStream();
            var encoder = await BitmapEncoder.CreateAsync(BitmapEncoder.PngEncoderId, output);
            encoder.SetSoftwareBitmap(bitmap);
            await encoder.FlushAsync();
            using var reader = new DataReader(output.GetInputStreamAt(0));
            uint length = await reader.LoadAsync((uint)output.Size);
            var bytes = new byte[length];
            reader.ReadBytes(bytes);
            _ctrl.Db.SetAvatar(peer, contactId, bytes);
            RefreshContactNames();
        }
        catch (Exception ex) when (ex is COMException or ArgumentException or IOException or UnauthorizedAccessException)
        {
            await ShowDialogAsync(new ContentDialog
            {
                Title = "无法更换头像",
                Content = "请选择一张可读取的图片。",
                CloseButtonText = "确定",
            });
        }
        finally
        {
            _avatarPickerOpen = false;
        }
    }
}
