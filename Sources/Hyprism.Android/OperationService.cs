// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

using Android.App;
using Android.Content;
using Android.Net.Wifi;
using Android.OS;
using Hyprism.Core.Infrastructure;

namespace Hyprism.Desktop.Android;

/// <summary>
/// A foreground service held while the launcher installs or updates the game. Android cuts an app's
/// network about five seconds after it leaves the screen or the screen turns off; a foreground
/// service keeps it, and the wake locks keep the CPU and Wi-Fi running for the 2 GB download.
/// </summary>
[Service(Name = "org.hyprism.launcher.OperationService", Exported = false)]
public sealed class OperationService : Service
{
    private const string ChannelId = "install";
    private const int NotificationId = 1;

    private static readonly Lock Gate = new();
    private static int _operations;

    private PowerManager.WakeLock? _wakeLock;
    private WifiManager.WifiLock? _wifiLock;

    /// <summary>Starts the service with the first operation; the last one disposed stops it.</summary>
    internal static IDisposable Begin()
    {
        lock (Gate)
        {
            if (++_operations == 1)
            {
                try
                {
                    var context = global::Android.App.Application.Context;
                    context.StartService(new Intent(context, typeof(OperationService)));
                }
                catch (Exception ex)
                {
                    // The install still works while the launcher stays on screen.
                    Logger.Warning("Android", $"Install service not started: {ex.Message}");
                }
            }
        }
        return new Scope();
    }

    private static void End()
    {
        lock (Gate)
        {
            if (--_operations > 0)
                return;
            var context = global::Android.App.Application.Context;
            context.StopService(new Intent(context, typeof(OperationService)));
        }
    }

    public override IBinder? OnBind(Intent? intent) => null;

    public override StartCommandResult OnStartCommand(Intent? intent, StartCommandFlags flags, int startId)
    {
        var manager = (NotificationManager)GetSystemService(NotificationService)!;
        manager.CreateNotificationChannel(
            new NotificationChannel(ChannelId, "Instalação do jogo", NotificationImportance.Low));
        var open = PendingIntent.GetActivity(
            this, 0, new Intent(this, typeof(MainActivity)), PendingIntentFlags.Immutable);
        StartForeground(NotificationId, new Notification.Builder(this, ChannelId)
            .SetContentTitle("Hytale")!
            .SetContentText("Baixando e instalando o jogo…")!
            .SetSmallIcon(global::Android.Resource.Drawable.StatSysDownload)!
            .SetContentIntent(open)!
            .SetOngoing(true)!
            .Build());

        if (_wakeLock is null)
        {
            _wakeLock = ((PowerManager)GetSystemService(PowerService)!)
                .NewWakeLock(WakeLockFlags.Partial, "hyprism:install");
            _wakeLock?.Acquire();
            _wifiLock = ((WifiManager)ApplicationContext!.GetSystemService(WifiService)!)
                .CreateWifiLock(global::Android.Net.WifiMode.FullHighPerf, "hyprism:install");
            _wifiLock?.Acquire();
        }
        Logger.Info("Android", "Install service running");
        return StartCommandResult.NotSticky;
    }

    public override void OnDestroy()
    {
        if (_wakeLock?.IsHeld == true)
            _wakeLock.Release();
        if (_wifiLock?.IsHeld == true)
            _wifiLock.Release();
        _wakeLock = null;
        _wifiLock = null;
        base.OnDestroy();
    }

    private sealed class Scope : IDisposable
    {
        private int _disposed;

        public void Dispose()
        {
            if (Interlocked.Exchange(ref _disposed, 1) == 0)
                End();
        }
    }
}
