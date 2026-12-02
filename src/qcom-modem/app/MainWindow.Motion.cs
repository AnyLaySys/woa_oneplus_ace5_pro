using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;
using Windows.Foundation;
namespace Modem.App;
public sealed partial class MainWindow
{
    private readonly Dictionary<FrameworkElement, Storyboard> _elementAnimations = new();
    private Storyboard? _callPageAnimation;
    private bool _contactsShown;
    private bool _callPageMoving;
    private double CallPageWidth => PageViewport.ActualWidth - PageViewport.Padding.Left - PageViewport.Padding.Right;
    private void OnPageViewportSizeChanged(object sender, SizeChangedEventArgs e)
    {
        var padding = PageViewport.Padding;
        PageViewportClip.Rect = new Rect(padding.Left, padding.Top,
            Math.Max(0, e.NewSize.Width - padding.Left - padding.Right),
            Math.Max(0, e.NewSize.Height - padding.Top - padding.Bottom));
        if (!_callPageMoving || e.NewSize.Width == e.PreviousSize.Width) return;
        if (_callPageAnimation is not null) ApplyCallPage(_contactsShown);
        else SetCallPageOffset(Math.Clamp(CallsPageOffset.X, -Math.Max(0, CallPageWidth), 0), Math.Max(0, CallPageWidth));
    }
    private void ApplyCallPage(bool contacts)
    {
        var previous = _callPageAnimation;
        _callPageAnimation = null;
        previous?.Stop();
        _contactsShown = contacts;
        _callPageMoving = false;
        bool callsSelected = CallsTab.IsChecked == true;
        PageCalls.Visibility = callsSelected && !contacts ? Visibility.Visible : Visibility.Collapsed;
        PageContacts.Visibility = callsSelected && contacts ? Visibility.Visible : Visibility.Collapsed;
        CallsPageOffset.X = ContactsPageOffset.X = 0;
        PageCalls.IsHitTestVisible = PageContacts.IsHitTestVisible = true;
        UpdateDialerBottomEdge();
    }
    private bool PrepareCallPageMotion(out double width)
    {
        width = CallPageWidth;
        if (!_uiSettings.AnimationsEnabled || width <= 0 || CallsTab.IsChecked != true) return false;
        if (_callPageMoving) return true;
        _callPageMoving = true;
        SetCallPageOffset(_contactsShown ? -width : 0, width);
        PageCalls.IsHitTestVisible = PageContacts.IsHitTestVisible = false;
        PageCalls.Visibility = PageContacts.Visibility = Visibility.Visible;
        UpdateDialerBottomEdge();
        return true;
    }
    private void SetCallPageOffset(double offset, double width)
    {
        CallsPageOffset.X = offset;
        ContactsPageOffset.X = offset + width;
    }
    private void MoveCallPageWithTouch(bool fromContacts, double distance)
    {
        if (!PrepareCallPageMotion(out double width)) return;
        SetCallPageOffset(Math.Clamp((fromContacts ? -width : 0) + distance, -width, 0), width);
    }
    private void SettleCallPage(bool contacts)
    {
        if (contacts == _contactsShown && !_callPageMoving) return;
        if (contacts != _contactsShown) ClosePeerDetails();
        if (!contacts) CloseContactEditor();
        if (contacts != _contactsShown) EndBatch();
        if (contacts && !_contactsShown) RefreshContactsUi();
        if (!PrepareCallPageMotion(out double width))
        {
            ApplyCallPage(contacts);
            return;
        }
        double current = CallsPageOffset.X;
        double destination = contacts ? -width : 0;
        if (Math.Abs(destination - current) < 1)
        {
            ApplyCallPage(contacts);
            return;
        }
        _contactsShown = contacts;
        var previous = _callPageAnimation;
        _callPageAnimation = null;
        previous?.Stop();
        SetCallPageOffset(current, width);
        int duration = (int)(140 + 100 * Math.Abs(destination - current) / width);
        var animation = new Storyboard();
        AddMotion(animation, CallsPageOffset, nameof(TranslateTransform.X), current, destination, duration);
        AddMotion(animation, ContactsPageOffset, nameof(TranslateTransform.X), current + width, destination + width, duration);
        _callPageAnimation = animation;
        animation.Completed += (_, _) =>
        {
            if (_callPageAnimation == animation) ApplyCallPage(contacts);
        };
        animation.Begin();
    }
    private static void AddMotion(Storyboard storyboard, DependencyObject target, string property,
        double from, double to, int milliseconds, bool layout = false)
    {
        var animation = new DoubleAnimation
        {
            From = from, To = to, Duration = new Duration(TimeSpan.FromMilliseconds(milliseconds)),
            EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut }, EnableDependentAnimation = layout
        };
        Storyboard.SetTarget(animation, target);
        Storyboard.SetTargetProperty(animation, property);
        storyboard.Children.Add(animation);
    }
    private void StopElementAnimation(FrameworkElement element)
    {
        if (_elementAnimations.Remove(element, out var animation)) animation.Stop();
    }
    private void PlayElementAnimation(FrameworkElement element, Storyboard animation, Action? finish = null)
    {
        _elementAnimations[element] = animation;
        animation.Completed += (_, _) =>
        {
            if (!_elementAnimations.TryGetValue(element, out var current) || current != animation) return;
            _elementAnimations.Remove(element);
            finish?.Invoke();
            animation.Stop();
        };
        animation.Begin();
    }
    private void CrossFadePanels(FrameworkElement outgoing, FrameworkElement incoming)
    {
        double outgoingOpacity = outgoing.Visibility == Visibility.Visible ? outgoing.Opacity : 0;
        double incomingOpacity = incoming.Visibility == Visibility.Visible ? incoming.Opacity : 0;
        StopElementAnimation(outgoing);
        StopElementAnimation(incoming);
        outgoing.IsHitTestVisible = false;
        incoming.IsHitTestVisible = true;
        incoming.Visibility = Visibility.Visible;
        if (!_uiSettings.AnimationsEnabled)
        {
            outgoing.Visibility = Visibility.Collapsed;
            outgoing.Opacity = incoming.Opacity = 1;
            return;
        }
        outgoing.Visibility = Visibility.Visible;
        var animation = new Storyboard();
        AddMotion(animation, outgoing, nameof(UIElement.Opacity), outgoingOpacity, 0, 200);
        AddMotion(animation, incoming, nameof(UIElement.Opacity), incomingOpacity, 1, 200);
        PlayElementAnimation(incoming, animation, () =>
        {
            outgoing.Visibility = Visibility.Collapsed;
            outgoing.Opacity = incoming.Opacity = 1;
        });
    }
    private void AnimateEntrance(FrameworkElement element, double x = 0, double y = 6)
    {
        bool moving = _elementAnimations.ContainsKey(element);
        var offset = element.RenderTransform as TranslateTransform;
        double fromX = moving ? offset?.X ?? 0 : x;
        double fromY = moving ? offset?.Y ?? 0 : y;
        double opacity = moving ? element.Opacity : 0.65;
        StopElementAnimation(element);
        if (offset is null) element.RenderTransform = offset = new TranslateTransform();
        offset.X = offset.Y = 0;
        element.Opacity = 1;
        if (!_uiSettings.AnimationsEnabled) return;
        var animation = new Storyboard();
        if (fromX != 0) AddMotion(animation, offset, nameof(TranslateTransform.X), fromX, 0, 220);
        if (fromY != 0) AddMotion(animation, offset, nameof(TranslateTransform.Y), fromY, 0, 220);
        AddMotion(animation, element, nameof(UIElement.Opacity), opacity, 1, 180);
        PlayElementAnimation(element, animation);
    }
    private void AnimatePanelVisibility(FrameworkElement element, bool show, double availableWidth)
    {
        bool visible = element.Visibility == Visibility.Visible;
        if (show == visible && (show == element.IsHitTestVisible || !visible)) return;
        if (!show && !element.IsHitTestVisible && _elementAnimations.ContainsKey(element)) return;
        double previousHeight = visible ? element.ActualHeight : 0;
        double previousOpacity = visible ? element.Opacity : 0;
        StopElementAnimation(element);
        element.IsHitTestVisible = show;
        if (!_uiSettings.AnimationsEnabled || availableWidth <= 0)
        {
            element.Visibility = show ? Visibility.Visible : Visibility.Collapsed;
            element.Opacity = 1;
            element.Height = double.NaN;
            return;
        }
        element.Visibility = Visibility.Visible;
        double height = 0;
        if (show)
        {
            element.Measure(new Size(availableWidth, double.PositiveInfinity));
            height = Math.Max(0, element.DesiredSize.Height - element.Margin.Top - element.Margin.Bottom);
        }
        var animation = new Storyboard();
        AddMotion(animation, element, nameof(FrameworkElement.Height), previousHeight, height, 210, layout: true);
        AddMotion(animation, element, nameof(UIElement.Opacity), previousOpacity, show ? 1 : 0, 170);
        PlayElementAnimation(element, animation, () => element.Visibility = show ? Visibility.Visible : Visibility.Collapsed);
    }
}
