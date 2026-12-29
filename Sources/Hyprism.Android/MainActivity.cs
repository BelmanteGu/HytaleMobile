// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

using Android.App;
using Android.Content.PM;
using Android.OS;
using Android.Views;
using Avalonia.Android;

namespace Hyprism.Desktop.Android;

[Activity(
    Label = "Hytale",
    Theme = "@style/HyprismTheme.NoActionBar",
    Icon = "@drawable/icon",
    MainLauncher = true,
    // One launcher window: a second one (opened from the icon or a notification while the first
    // lives) would take the shared view, which Avalonia refuses.
    LaunchMode = LaunchMode.SingleTask,
    ScreenOrientation = ScreenOrientation.SensorLandscape,
    ConfigurationChanges = ConfigChanges.Orientation | ConfigChanges.ScreenSize | ConfigChanges.UiMode)]
public sealed class MainActivity : AvaloniaMainActivity
{
    public override void OnWindowFocusChanged(bool hasFocus)
    {
        base.OnWindowFocusChanged(hasFocus);
        if (hasFocus)
            HideSystemBars();
    }

    // Out of sight (the game is in front) the launcher takes its content off the window. Without a surface
    // nothing paces the animations: they kept one core busy all through play, even with the content hidden.
    private object? _content;

    protected override void OnStart()
    {
        base.OnStart();
        if (_content is null)
            return;
        Content = _content;
        _content = null;
    }

    protected override void OnStop()
    {
        _content ??= Content;
        Content = null;
        base.OnStop();
    }

    // The launcher fills the screen like the game: the status and navigation bars come back for a
    // moment on a swipe from the edge.
    private void HideSystemBars()
    {
        if (Window is null || Build.VERSION.SdkInt < BuildVersionCodes.R)
            return;
        Window.SetDecorFitsSystemWindows(false);
        var controller = Window.InsetsController;
        if (controller is null)
            return;
        controller.Hide(WindowInsets.Type.SystemBars());
        controller.SystemBarsBehavior = (int)WindowInsetsControllerBehavior.ShowTransientBarsBySwipe;
    }
}
