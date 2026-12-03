using System.Globalization;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using Microsoft.Data.Sqlite;
using Microsoft.UI;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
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
public readonly record struct AvatarSpec(string Peer, string Name, long ContactId, double Size = 40, int Version = 0);
public static class PeerAvatar
{
    private static readonly SolidColorBrush[] AvatarBrushes =
    [
        new(Color.FromArgb(255, 39, 97, 149)), new(Color.FromArgb(255, 93, 73, 157)),
        new(Color.FromArgb(255, 36, 113, 103)), new(Color.FromArgb(255, 149, 65, 102)),
        new(Color.FromArgb(255, 146, 76, 39)), new(Color.FromArgb(255, 57, 104, 74)),
        new(Color.FromArgb(255, 149, 58, 72)), new(Color.FromArgb(255, 65, 89, 142)),
    ];
    private static readonly SolidColorBrush WhiteBrush = new(Colors.White);
    private static readonly Dictionary<string, BitmapImage?> Cache = new(StringComparer.Ordinal);
    private static int _version;
    public static readonly DependencyProperty SpecProperty = DependencyProperty.RegisterAttached(
        "Spec", typeof(AvatarSpec), typeof(PeerAvatar), new PropertyMetadata(default(AvatarSpec), OnSpecChanged));
    private static readonly DependencyProperty TokenProperty = DependencyProperty.RegisterAttached(
        "Token", typeof(int), typeof(PeerAvatar), new PropertyMetadata(0));
    public static AvatarSpec GetSpec(DependencyObject target) => (AvatarSpec)target.GetValue(SpecProperty);
    public static void SetSpec(DependencyObject target, AvatarSpec value) => target.SetValue(SpecProperty, value);
    public static AvatarSpec Create(string peer, string name, long contactId, double size = 40) => new(peer, name, contactId, size, _version);
    public static void Invalidate()
    {
        _version++;
        Cache.Clear();
    }
    private static void OnSpecChanged(DependencyObject target, DependencyPropertyChangedEventArgs e)
    {
        if (target is not Border border || e.NewValue is not AvatarSpec spec) return;
        int token = (int)border.GetValue(TokenProperty) + 1;
        border.SetValue(TokenProperty, token);
        string identity = spec.ContactId > 0 ? $"contact:{spec.ContactId}" : PhoneDatabase.NormalizePeer(spec.Peer ?? "");
        if (Cache.TryGetValue(identity, out var cached) && cached is not null)
        {
            border.Background = new ImageBrush { ImageSource = cached, Stretch = Stretch.UniformToFill };
            border.Child = null;
            return;
        }
        int colorIndex = SHA256.HashData(Encoding.UTF8.GetBytes(identity))[0] % AvatarBrushes.Length;
        border.Background = AvatarBrushes[colorIndex];
        border.Child = CreatePlaceholder(spec);
        if (!Cache.ContainsKey(identity)) LoadAsync(border, spec, identity, token, _version);
    }
    private static UIElement CreatePlaceholder(AvatarSpec spec)
    {
        double size = spec.Size > 0 ? spec.Size : 40;
        string peer = spec.Peer ?? "";
        string name = spec.Name ?? "";
        string? initial = spec.ContactId > 0 && !string.IsNullOrWhiteSpace(name) ? name.Trim() :
            !string.IsNullOrWhiteSpace(name) && !PhoneDatabase.IsPhoneNumber(name) && name != "未知号码" ? name.Trim() :
            !string.IsNullOrWhiteSpace(peer) && !PhoneDatabase.IsPhoneNumber(peer) && peer != "未知号码" ? peer.Trim() : null;
        if (initial is null)
            return new FontIcon
            {
                Glyph = "\xE77B",
                FontSize = size * 0.45,
                Foreground = WhiteBrush,
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center,
            };
        return new TextBlock
        {
            Text = StringInfo.GetNextTextElement(initial),
            FontSize = size * 0.45,
            TextAlignment = TextAlignment.Center,
            TextLineBounds = TextLineBounds.Tight,
            OpticalMarginAlignment = OpticalMarginAlignment.TrimSideBearings,
            IsTextScaleFactorEnabled = false,
            FontWeight = FontWeights.SemiBold,
            Foreground = WhiteBrush,
            HorizontalAlignment = HorizontalAlignment.Stretch,
            VerticalAlignment = VerticalAlignment.Center,
        };
    }
    private static async void LoadAsync(Border border, AvatarSpec spec, string cacheKey, int token, int version)
    {
        byte[]? bytes;
        try { bytes = await Task.Run(() => App.Controller.Db.GetAvatar(spec.Peer ?? "", spec.ContactId)); }
        catch (Exception ex) when (ex is ObjectDisposedException or SqliteException) { return; }
        if (version != _version) return;
        if (bytes is null)
        {
            Cache[cacheKey] = null;
            return;
        }
        try
        {
            using var stream = new MemoryStream(bytes).AsRandomAccessStream();
            var image = new BitmapImage();
            await image.SetSourceAsync(stream);
            if (version != _version) return;
            Cache[cacheKey] = image;
            if ((int)border.GetValue(TokenProperty) != token) return;
            border.Background = new ImageBrush { ImageSource = image, Stretch = Stretch.UniformToFill };
            border.Child = null;
        }
        catch (Exception ex) when (ex is COMException or ArgumentException or IOException)
        {
            if (version == _version) Cache[cacheKey] = null;
        }
    }
}
public sealed partial class MainWindow
{
    private bool _avatarPickerOpen;
    private async void OnRecordAvatarClick(object sender, RoutedEventArgs e)
    {
        if (sender is not Button { Tag: RecordItem item }) return;
        if (item is ConversationItem && _conversationHeld) return;
        await PickAvatarAsync(item.PeerNumber, item.ContactId);
    }
    private static Border CreatePeerAvatar(string peer, string name, long contactId, double size = 40)
    {
        var avatar = new Border { Width = size, Height = size, CornerRadius = new CornerRadius(size / 2) };
        PeerAvatar.SetSpec(avatar, PeerAvatar.Create(peer, name, contactId, size));
        return avatar;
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
