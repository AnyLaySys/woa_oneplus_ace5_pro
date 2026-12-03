using System.Numerics;
using Microsoft.UI.Composition;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Hosting;
using Microsoft.UI.Xaml.Media.Animation;
using Windows.Foundation;
namespace Modem.App;
public sealed partial class MainWindow
{
    private sealed record CompositionMotion(int Token, CompositionAnimation[] Animations);
    private readonly Dictionary<FrameworkElement, Storyboard> _elementAnimations = new();
    private readonly Dictionary<UIElement, CompositionMotion> _compositionMotions = new();
    private CubicBezierEasingFunction? _decelerateEase;
    private int _motionSequence;
    private int _callPageToken;
    private CompositionAnimation[]? _callPageAnimations;
    private bool _contactsShown;
    private bool _callPageMoving;
    private Compositor MotionCompositor => ElementCompositionPreview.GetElementVisual(RootGrid).Compositor;
    private CubicBezierEasingFunction DecelerateEase => _decelerateEase ??=
        MotionCompositor.CreateCubicBezierEasingFunction(new Vector2(0.1f, 0.9f), new Vector2(0.2f, 1f));
    private double CallPageWidth => PageViewport.ActualWidth - PageViewport.Padding.Left - PageViewport.Padding.Right;
    private void OnPageViewportSizeChanged(object sender, SizeChangedEventArgs e)
    {
        var padding = PageViewport.Padding;
        PageViewportClip.Rect = new Rect(padding.Left, padding.Top,
            Math.Max(0, e.NewSize.Width - padding.Left - padding.Right),
            Math.Max(0, e.NewSize.Height - padding.Top - padding.Bottom));
        if (!_callPageMoving || e.NewSize.Width == e.PreviousSize.Width) return;
        if (_callPageAnimations is not null) ApplyCallPage(_contactsShown);
        else SetCallPageOffset(Math.Clamp(PageCalls.Translation.X, -Math.Max(0, CallPageWidth), 0), Math.Max(0, CallPageWidth));
    }
    private void StopCallPageAnimation()
    {
        _callPageToken++;
        if (_callPageAnimations is not { } animations) return;
        _callPageAnimations = null;
        PageCalls.StopAnimation(animations[0]);
        PageContacts.StopAnimation(animations[1]);
    }
    private void ApplyCallPage(bool contacts)
    {
        StopCallPageAnimation();
        _contactsShown = contacts;
        _callPageMoving = false;
        bool callsSelected = CallsTab.IsChecked == true;
        PageCalls.Visibility = callsSelected && !contacts ? Visibility.Visible : Visibility.Collapsed;
        PageContacts.Visibility = callsSelected && contacts ? Visibility.Visible : Visibility.Collapsed;
        PageCalls.Translation = PageContacts.Translation = Vector3.Zero;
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
        PageCalls.Translation = new Vector3((float)offset, 0f, 0f);
        PageContacts.Translation = new Vector3((float)(offset + width), 0f, 0f);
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
        bool interrupting = _callPageAnimations is not null;
        double current = PageCalls.Translation.X;
        double destination = contacts ? -width : 0;
        if (!interrupting && Math.Abs(destination - current) < 1)
        {
            ApplyCallPage(contacts);
            return;
        }
        _contactsShown = contacts;
        int token = ++_callPageToken;
        int duration = (int)(160 + 100 * Math.Clamp(Math.Abs(destination - current) / width, 0.2, 1));
        var callsAnim = CreateTranslationAnimation(interrupting ? null : new Vector3((float)current, 0f, 0f),
            new Vector3((float)destination, 0f, 0f), duration);
        var contactsAnim = CreateTranslationAnimation(interrupting ? null : new Vector3((float)(current + width), 0f, 0f),
            new Vector3((float)(destination + width), 0f, 0f), duration);
        _callPageAnimations = [callsAnim, contactsAnim];
        var batch = MotionCompositor.CreateScopedBatch(CompositionBatchTypes.Animation);
        PageCalls.StartAnimation(callsAnim);
        PageContacts.StartAnimation(contactsAnim);
        batch.Completed += (_, _) =>
        {
            if (_callPageToken == token) ApplyCallPage(contacts);
        };
        batch.End();
    }
    private Vector3KeyFrameAnimation CreateTranslationAnimation(Vector3? from, Vector3 to, int milliseconds)
    {
        var animation = MotionCompositor.CreateVector3KeyFrameAnimation();
        animation.Target = "Translation";
        if (from is { } start) animation.InsertKeyFrame(0f, start);
        else animation.InsertExpressionKeyFrame(0f, "this.StartingValue");
        animation.InsertKeyFrame(1f, to, DecelerateEase);
        animation.Duration = TimeSpan.FromMilliseconds(milliseconds);
        return animation;
    }
    private ScalarKeyFrameAnimation CreateOpacityAnimation(float? from, float to, int milliseconds)
    {
        var animation = MotionCompositor.CreateScalarKeyFrameAnimation();
        animation.Target = "Opacity";
        if (from is { } start) animation.InsertKeyFrame(0f, start);
        else animation.InsertExpressionKeyFrame(0f, "this.StartingValue");
        animation.InsertKeyFrame(1f, to, DecelerateEase);
        animation.Duration = TimeSpan.FromMilliseconds(milliseconds);
        return animation;
    }
    private void PlayCompositionAnimation(UIElement element, CompositionAnimation[] animations, Action? finish = null)
    {
        int token = ++_motionSequence;
        _compositionMotions[element] = new CompositionMotion(token, animations);
        var batch = MotionCompositor.CreateScopedBatch(CompositionBatchTypes.Animation);
        foreach (var animation in animations) element.StartAnimation(animation);
        batch.Completed += (_, _) =>
        {
            if (!_compositionMotions.TryGetValue(element, out var current) || current.Token != token) return;
            _compositionMotions.Remove(element);
            finish?.Invoke();
            foreach (var animation in animations) element.StopAnimation(animation);
        };
        batch.End();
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
        if (_compositionMotions.Remove(element, out var motion))
            foreach (var anim in motion.Animations) element.StopAnimation(anim);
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
        bool outgoingMoving = _compositionMotions.ContainsKey(outgoing);
        bool incomingMoving = _compositionMotions.ContainsKey(incoming);
        StopElementAnimation(outgoing);
        StopElementAnimation(incoming);
        outgoing.IsHitTestVisible = false;
        incoming.IsHitTestVisible = true;
        incoming.Visibility = Visibility.Visible;
        incoming.Opacity = 1;
        if (!_uiSettings.AnimationsEnabled)
        {
            outgoing.Visibility = Visibility.Collapsed;
            outgoing.Opacity = 1;
            return;
        }
        outgoing.Visibility = Visibility.Visible;
        outgoing.Opacity = 1;
        PlayCompositionAnimation(outgoing, [CreateOpacityAnimation(outgoingMoving ? null : 1f, 0f, 180)], () =>
        {
            outgoing.Visibility = Visibility.Collapsed;
            outgoing.Opacity = 1;
        });
        PlayCompositionAnimation(incoming, [CreateOpacityAnimation(incomingMoving ? null : 0f, 1f, 180)]);
    }
    private void AnimateEntrance(FrameworkElement element, double x = 0, double y = 6)
    {
        StopElementAnimation(element);
        element.Translation = Vector3.Zero;
        element.Opacity = 1;
        if (!_uiSettings.AnimationsEnabled) return;
        var animations = new List<CompositionAnimation>(2);
        if (x != 0 || y != 0)
            animations.Add(CreateTranslationAnimation(new Vector3((float)x, (float)y, 0f), Vector3.Zero, 220));
        animations.Add(CreateOpacityAnimation(0.15f, 1f, 150));
        PlayCompositionAnimation(element, [.. animations]);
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
