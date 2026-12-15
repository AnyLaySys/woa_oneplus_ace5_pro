using System.Globalization;
using System.Text;
using System.Xml.Linq;
using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.Svg;
using Microsoft.Graphics.Canvas.Text;
using Microsoft.UI;
using Windows.Foundation;

namespace ScrOff.App;

[Flags]
internal enum AodVisibility { Date = 1, Weekday = 2, Battery = 4, Charging = 8, Low = 16, Saver = 32, InvalidBattery = 64 }

internal sealed class AodScene
{
    public const int Version = 4;
    private const int HeaderBytes = 524, Units = 10000;
    private const uint Background = 0xff000000, TextColor = 0xffeeeeee;
    private enum Value { Literal, Hour, Minute, Month, Day, Weekday, Level }
    [Flags]
    private enum Mode { Index = 0, Decimal = 1, TwoDigits = 2, Center = 4, Fill = 8 }
    private record Sprite(int Width, int Height, byte[] Mask);
    private record Layer(int Sprite, Value Value, Mode Mode, int Visibility, int X, int Gap, uint Color);
    private record Group(int First, int Count, int Width, AodVisibility Visibility);
    private record Row(int First, int Count, int Height, int Before, int Gap);
    private readonly List<Sprite> sprites = [];
    private readonly List<Layer> layers = [];
    private readonly List<Group> groups = [];
    private readonly List<Row> rows = [];
    private static readonly int[] Anchors = [3333, 5000, 6667];
    private const int AnchorX = 5000;

    public static AodScene Create(string clockFamily, string infoFamily, int size, int style)
    {
        var scene = new AodScene();
        using var device = new CanvasDevice(forceSoftwareRenderer: true);
        bool stacked = style == 1;
        int frame = (stacked ? 160 : 135) * size / 100, info = (stacked ? 48 : 40) * size / 100;
        int clockGap = frame * 8 / 45, dateGap = Math.Max(1, info * 3 / 20);
        int clock = scene.AddGlyphs(device, "0123456789", clockFamily, frame);
        Layer Run(Value value, int gap = 0) => new(clock, value, Mode.TwoDigits, 0, gap, clockGap, TextColor);
        if (stacked)
        {
            scene.AddRow(frame, 0, 0, scene.AddGroup(0, 0, Run(Value.Hour)));
            scene.AddRow(frame, frame * 3 / 10, 0, scene.AddGroup(0, 0, Run(Value.Minute)));
        }
        else
        {
            int colon = scene.AddGlyphs(device, ":", clockFamily, size);
            scene.AddRow(frame, 0, 0, scene.AddGroup(0, 0, Run(Value.Hour),
                new(colon, Value.Literal, Mode.Index, 0, clockGap * 2, 0, TextColor), Run(Value.Minute, clockGap * 2)));
        }

        int digits = scene.AddGlyphs(device, "0123456789月日", infoFamily, info);
        int weekdayStart = scene.AddGlyphs(device, "星期一二三四五六日", infoFamily, info);
        var weekdayGlyphs = scene.sprites.GetRange(weekdayStart, 9);
        scene.sprites.RemoveRange(weekdayStart, weekdayGlyphs.Count);
        int weekdays = scene.sprites.Count;
        for (int day = 0; day < 7; day++)
        {
            Sprite[] parts = [weekdayGlyphs[0], weekdayGlyphs[1], weekdayGlyphs[day + 2]];
            int gap = Math.Max(1, info / 8), width = parts.Sum(sprite => sprite.Width) + 2 * gap;
            int height = parts.Max(sprite => sprite.Height), left = 0;
            var mask = new byte[width * height];
            foreach (var part in parts)
            {
                int top = (height - part.Height) / 2;
                for (int y = 0; y < part.Height; y++)
                    part.Mask.AsSpan(y * part.Width, part.Width).CopyTo(mask.AsSpan((top + y) * width + left));
                left += part.Width + gap;
            }
            scene.sprites.Add(new Sprite(width, height, mask));
        }
        int date = scene.AddGroup(0, AodVisibility.Date,
            new(digits, Value.Month, Mode.Decimal, 0, 0, dateGap, TextColor),
            new(digits + 10, Value.Literal, Mode.Index, 0, dateGap, 0, TextColor),
            new(digits, Value.Day, Mode.Decimal, 0, dateGap, dateGap, TextColor),
            new(digits + 11, Value.Literal, Mode.Index, 0, dateGap, 0, TextColor));
        int weekday = scene.AddGroup(0, AodVisibility.Weekday,
            new Layer(weekdays, Value.Weekday, Mode.Index, 0, 0, 0, TextColor));
        var monday = scene.sprites[weekdays];
        int firstInk = Array.FindIndex(monday.Mask, static alpha => alpha != 0);
        int lastInk = Array.FindLastIndex(monday.Mask, static alpha => alpha != 0);
        int weekdayHeight = firstInk < 0 ? info : lastInk / monday.Width - firstInk / monday.Width + 1;
        int battery = scene.AddBattery(device, (stacked ? 106 : 88) * size / 100, weekdayHeight, out int batteryHeight);
        scene.AddRow(Math.Max(info, batteryHeight), 90 * size / 100, info * 3 / 4, date, weekday, battery);
        return scene;
    }

    private int AddBattery(CanvasDevice device, int pixels, int bodyPixels, out int height)
    {
        using var resource = typeof(AodScene).Assembly.GetManifestResourceStream("BatteryGauge.xaml")!;
        var gauge = XDocument.Load(resource);
        XNamespace x = "http://schemas.microsoft.com/winfx/2006/xaml";
        XElement Named(string name) => gauge.Descendants().Single(e => (string?)e.Attribute(x + "Name") == name);
        XElement Resource(string key) => gauge.Descendants().Single(e => (string?)e.Attribute(x + "Key") == key);
        float Read(XElement element, string attribute) => float.Parse(element.Attribute(attribute)!.Value, CultureInfo.InvariantCulture);
        string Setter(string name) => Resource("ChargeNumber").Elements().Single(e => (string?)e.Attribute("Property") == name).Attribute("Value")!.Value;
        var body = Named("Body");
        var bounds = body.Parent!;
        float gridWidth = Read(bounds, "Width"), gridHeight = Read(bounds, "Height");
        float nominalScale = pixels / gridWidth;
        float bodyWidth = Read(body, "Width"), bodyHeight = Read(body, "Height");
        float scale = bodyPixels / bodyHeight;
        int Px(float value) => Math.Max(1, (int)MathF.Round(value * scale));
        height = Math.Max(bodyPixels, (int)MathF.Round(gridHeight * nominalScale));
        float radius = Read(Named("Track"), "CornerRadius") * scale;
        int width = Px(bodyWidth);
        int bodyLeft = Px((gridWidth - bodyWidth) / 2);
        int track = AddMask(device, width, bodyPixels,
            drawing => drawing.FillRoundedRectangle(0, 0, width, bodyPixels, radius, radius, Colors.White));
        float stroke = Read(body.Elements().Last(), "BorderThickness") * scale;
        int border = AddMask(device, width, bodyPixels, drawing => drawing.DrawRoundedRectangle(stroke / 2, stroke / 2,
            width - stroke, bodyPixels - stroke, radius - stroke / 2, radius - stroke / 2, Colors.White, stroke));
        var terminal = Named("Terminal");
        int terminalWidth = Px(Read(terminal, "Width")), terminalHeight = Px(Read(terminal, "Height"));
        var terminalMargin = terminal.Attribute("Margin")!.Value.Split(',');
        int terminalLeft = Px(gridWidth - Read(terminal, "Width") - float.Parse(terminalMargin[2], CultureInfo.InvariantCulture));
        int terminalSprite = AddMask(device, terminalWidth, terminalHeight, drawing => drawing.FillRoundedRectangle(
            0, 0, terminalWidth, terminalHeight, Read(terminal, "CornerRadius") * scale, Read(terminal, "CornerRadius") * scale, Colors.White));
        var icon = Named("StateIcon");
        int iconPixels = Px(Read(icon, "Height"));
        int iconLeft = Px(float.Parse(icon.Attribute("Margin")!.Value.Split(',')[0], CultureInfo.InvariantCulture));
        int AddIcon(string key)
        {
            string path = Resource(key).Attribute("Data")!.Value;
            using var svg = CanvasSvgDocument.LoadFromXml(device,
                $"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 27 27'><path fill='white' d='{path}' /></svg>");
            return AddMask(device, iconPixels, iconPixels, drawing => drawing.DrawSvg(svg, new Size(iconPixels, iconPixels)));
        }
        int bolt = AddIcon("ChargingIcon"), low = AddIcon("LowIcon");
        int saver = AddIcon("SaverIcon"), unavailable = AddIcon("UnavailableIcon");

        int number = sprites.Count;
        using var format = new CanvasTextFormat
        {
            FontFamily = Setter("FontFamily"),
            WordWrapping = CanvasWordWrapping.NoWrap,
            FontSize = float.Parse(Setter("FontSize"), CultureInfo.InvariantCulture) * Math.Min(scale, nominalScale) * 1.78f,
            FontWeight = (Windows.UI.Text.FontWeight)typeof(Microsoft.UI.Text.FontWeights).GetProperty(Setter("FontWeight"))!.GetValue(null)!
        };
        float spacing = float.Parse(Setter("CharacterSpacing"), CultureInfo.InvariantCulture) * format.FontSize / 1000;
        for (int percent = 0; percent <= 101; percent++)
        {
            string text = percent <= 100 ? percent.ToString(CultureInfo.InvariantCulture) : "—";
            using var layout = new CanvasTextLayout(device, text, format, 0, 0);
            layout.SetCharacterSpacing(0, text.Length, spacing / 2, spacing / 2, 0);
            AddTextMask(device, layout);
        }

        int Visible(AodVisibility requires, AodVisibility excludes = 0) => (int)requires | ((int)excludes << 8);
        Layer Art(int sprite, int left, uint color, int visible = 0, Mode mode = Mode.Index) =>
            new(sprite, Value.Literal, mode, visible, left - bodyLeft, 0, color);
        const AodVisibility special = AodVisibility.Charging | AodVisibility.Low | AodVisibility.Saver;
        const AodVisibility invalid = AodVisibility.InvalidBattery;
        int showNormal = Visible(0, special | invalid);
        int showLow = Visible(AodVisibility.Low, AodVisibility.Charging | AodVisibility.Saver);
        int showCharging = Visible(AodVisibility.Charging);
        int showSaver = Visible(AodVisibility.Saver);
        return AddGroup(iconLeft + iconPixels - bodyLeft, AodVisibility.Battery,
            Art(track, bodyLeft, 0xffe0e3e8),
            Art(track, bodyLeft, 0xff202226, showNormal, Mode.Fill),
            Art(track, bodyLeft, 0xffb3261e, showLow, Mode.Fill),
            Art(track, bodyLeft, 0xff16713d, Visible(AodVisibility.Charging, AodVisibility.Saver), Mode.Fill),
            Art(track, bodyLeft, 0xff825500, showSaver, Mode.Fill),
            new Layer(number, Value.Level, Mode.Center, Visible(0, invalid), Px(gridWidth / 2) - bodyLeft, 0, 0xffffffff),
            Art(number + 101, Px(gridWidth / 2), 0xffffffff, Visible(invalid), Mode.Center),
            Art(border, bodyLeft, 0x19000000),
            Art(terminalSprite, terminalLeft, 0xff202226, showNormal),
            Art(low, iconLeft, 0xffb3261e, showLow),
            Art(saver, iconLeft, 0xff825500, Visible(AodVisibility.Saver, AodVisibility.Charging)),
            Art(bolt, iconLeft, 0xff16713d, showCharging),
            Art(unavailable, iconLeft, 0xff73777f, Visible(invalid)));
    }

    private int AddGlyphs(CanvasDevice device, string text, string family, int frame)
    {
        int first = sprites.Count;
        using var format = new CanvasTextFormat { FontFamily = family, FontSize = frame };
        foreach (char glyph in text)
        {
            format.FontSize = frame;
            using var measure = new CanvasTextLayout(device, glyph.ToString(), format, 0, 0);
            var bounds = measure.DrawBounds;
            format.FontSize *= (frame - Math.Max(2, frame / 32f)) / (float)Math.Max(1, Math.Max(bounds.Width, bounds.Height));
            using var layout = new CanvasTextLayout(device, glyph.ToString(), format, 0, 0);
            AddTextMask(device, layout);
        }
        return first;
    }

    private void AddTextMask(CanvasDevice device, CanvasTextLayout layout)
    {
        var bounds = layout.DrawBounds;
        int width = Math.Max(1, (int)Math.Ceiling(bounds.Width)), height = Math.Max(1, (int)Math.Ceiling(bounds.Height));
        AddMask(device, width, height, drawing => drawing.DrawTextLayout(layout,
            (float)((width - bounds.Width) / 2 - bounds.X), (float)((height - bounds.Height) / 2 - bounds.Y), Colors.White));
    }

    private int AddMask(CanvasDevice device, int width, int height, Action<CanvasDrawingSession> draw)
    {
        using var target = new CanvasRenderTarget(device, width, height, 96);
        using (var drawing = target.CreateDrawingSession())
        {
            drawing.Clear(Windows.UI.Color.FromArgb(255, 0, 0, 0));
            drawing.TextAntialiasing = CanvasTextAntialiasing.Grayscale;
            draw(drawing);
        }
        byte[] rgba = target.GetPixelBytes(), mask = new byte[width * height];
        for (int i = 0; i < mask.Length; i++) mask[i] = rgba[i * 4];
        sprites.Add(new Sprite(width, height, mask));
        return sprites.Count - 1;
    }

    private int AddGroup(int width, AodVisibility visible, params Layer[] content)
    {
        groups.Add(new Group(layers.Count, content.Length, width, visible));
        layers.AddRange(content);
        return groups.Count - 1;
    }

    private void AddRow(int height, int before, int gap, params int[] content) =>
        rows.Add(new Row(content[0], content.Length, height, before, gap));

    public byte[] Serialize(string family, int size, int style)
    {
        using var stream = new MemoryStream();
        using var writer = new BinaryWriter(stream);
        writer.Write(Version);
        writer.Write(size);
        writer.Write(style);
        var name = new byte[512];
        Encoding.Unicode.GetBytes(family, name.AsSpan(0, name.Length - sizeof(char)));
        writer.Write(name);
        writer.Write(rows.Count); writer.Write(groups.Count); writer.Write(layers.Count); writer.Write(sprites.Count);
        writer.Write(AnchorX);
        foreach (int anchor in Anchors) writer.Write(anchor);
        writer.Write(Background);
        foreach (var row in rows)
        {
            writer.Write(row.First); writer.Write(row.Count); writer.Write(row.Height);
            writer.Write(row.Before); writer.Write(row.Gap); writer.Write(0);
        }
        foreach (var group in groups)
        {
            writer.Write(group.First); writer.Write(group.Count); writer.Write(group.Width); writer.Write((int)group.Visibility);
        }
        foreach (var layer in layers)
        {
            writer.Write(layer.Sprite); writer.Write((int)layer.Value); writer.Write((int)layer.Mode);
            writer.Write(layer.Visibility); writer.Write(layer.X); writer.Write(layer.Gap); writer.Write(layer.Color);
        }
        int offset = HeaderBytes + 36 + rows.Count * 24 + groups.Count * 16 + layers.Count * 28 + sprites.Count * 12;
        foreach (var sprite in sprites)
        {
            writer.Write(sprite.Width); writer.Write(sprite.Height); writer.Write(offset);
            offset += sprite.Mask.Length;
        }
        foreach (var sprite in sprites) writer.Write(sprite.Mask);
        return stream.ToArray();
    }

    public void Render(uint[] pixels, int width, int height, int sample, int zone, AodVisibility visibility,
        DateTime now, int percent)
    {
        int[] values = [0, now.Hour, now.Minute, now.Month, now.Day, ((int)now.DayOfWeek + 6) % 7, percent];
        bool Visible(int requirement) =>
            ((int)visibility & (requirement & 255)) == (requirement & 255) && ((int)visibility & (requirement >> 8)) == 0;
        int[] Indices(Layer layer)
        {
            int value = values[(int)layer.Value], first = layer.Sprite;
            return (layer.Mode & (Mode)3) == Mode.Index ? [first + value] :
                value >= 100 ? [first + value / 100, first + value / 10 % 10, first + value % 10] :
                value >= 10 || (layer.Mode & (Mode)3) == Mode.TwoDigits ? [first + value / 10, first + value % 10] : [first + value];
        }
        int LayerWidth(Layer layer, int[] indices) => indices.Sum(i => sprites[i].Width) + (indices.Length - 1) * layer.Gap;

        var rowSizes = rows.Select(row =>
        {
            var active = groups.Skip(row.First).Take(row.Count).Where(group => Visible((int)group.Visibility))
                .Select(group =>
                {
                    var items = layers.Skip(group.First).Take(group.Count).Where(layer => Visible(layer.Visibility))
                        .Select(layer =>
                        {
                            int[] indices = Indices(layer);
                            return (Layer: layer, Indices: indices, Width: LayerWidth(layer, indices));
                        }).ToArray();
                    return (Group: group, Items: items, Width: group.Width != 0 ? group.Width :
                        items.Sum(item => item.Layer.X + item.Width));
                }).Where(group => group.Width > 0).ToArray();
            return (Row: row, Active: active, Width: active.Sum(group => group.Width) + Math.Max(0, active.Length - 1) * row.Gap);
        }).Where(row => row.Width > 0).ToArray();
        Array.Fill(pixels, Background);
        if (rowSizes.Length == 0) return;
        int boxWidth = rowSizes.Max(row => row.Width), boxHeight = rowSizes.Sum(row => row.Row.Height + row.Row.Before);
        int scale = Math.Min(1024, Math.Min(width * 1024 / boxWidth, height * 1024 / boxHeight));
        int Scale(int length) => length * scale / 1024;
        int originX = Math.Clamp(width * AnchorX / Units - Scale(boxWidth) / 2, 0, width - Scale(boxWidth));
        int originY = Math.Clamp(height * Anchors[zone] / Units - Scale(boxHeight) / 2, 0, height - Scale(boxHeight));
        int pitch = width / sample;
        void Blit(Sprite sprite, int x, int y, uint color, int fill)
        {
            int left = originX + Scale(x), top = originY + Scale(y);
            int scaledWidth = Scale(x + sprite.Width) - Scale(x), scaledHeight = Scale(y + sprite.Height) - Scale(y);
            int right = left + scaledWidth * fill / 100, bottom = top + scaledHeight;
            for (int yy = Math.Max(0, (top + sample - 1) / sample); yy < Math.Min(height / sample, (bottom + sample - 1) / sample); yy++)
                for (int xx = Math.Max(0, (left + sample - 1) / sample); xx < Math.Min(pitch, (right + sample - 1) / sample); xx++)
                {
                    int target = yy * pitch + xx;
                    uint alpha = sprite.Mask[(yy * sample - top) * sprite.Height / scaledHeight * sprite.Width +
                        (xx * sample - left) * sprite.Width / scaledWidth] * (color >> 24) / 255;
                    if (alpha != 0) pixels[target] = Blend(pixels[target], color, alpha);
                }
        }
        int y = 0;
        foreach (var row in rowSizes)
        {
            y += row.Row.Before;
            int x = (boxWidth - row.Width) / 2;
            foreach (var (group, items, groupWidth) in row.Active)
            {
                int cursor = x;
                foreach (var (layer, indices, layerWidth) in items)
                {
                    int left = (group.Width != 0 ? x : cursor) + layer.X;
                    if ((layer.Mode & Mode.Center) != 0) left -= layerWidth / 2;
                    foreach (int index in indices)
                    {
                        var sprite = sprites[index];
                        Blit(sprite, left, y + (row.Row.Height - sprite.Height) / 2, layer.Color,
                            (layer.Mode & Mode.Fill) != 0 ? percent : 100);
                        left += sprite.Width + layer.Gap;
                    }
                    cursor += layer.X + layerWidth;
                }
                x += groupWidth + row.Row.Gap;
            }
            y += row.Row.Height;
        }
    }

    private static uint Blend(uint background, uint foreground, uint opacity)
    {
        uint alpha = opacity + (opacity >> 7), inverse = 256 - alpha;
        uint rb = (((foreground & 0xff00ff) * alpha + (background & 0xff00ff) * inverse) >> 8) & 0xff00ff;
        uint g = (((foreground & 0xff00) * alpha + (background & 0xff00) * inverse) >> 8) & 0xff00;
        return 0xff000000 | rb | g;
    }
}
