// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

using System.Text.Json;
using Android.Content;
using Hyprism.Desktop.Platform;

namespace Hyprism.Desktop.Android;

/// <summary>
/// Keeps the graphics page's choices in the preferences the game half reads when it starts
/// (GameSettings.java). SetupActivity writes the game's own options into its Settings.json once per change,
/// so what the player later changes inside the game stays.
/// </summary>
internal sealed class AndroidGameGraphics : IGameGraphicsStore
{
    private const string ModeKey = "graphicsMode", OptionsKey = "graphicsOptions", PendingKey = "graphicsPending";

    // MultiProcess reads the file again when the game's process has changed it.
#pragma warning disable CA1422, CS0618
    private static ISharedPreferences Preferences =>
        global::Android.App.Application.Context.GetSharedPreferences("game-settings", FileCreationMode.MultiProcess)!;
#pragma warning restore CA1422, CS0618

    public string Mode => Preferences.GetString(ModeKey, null) ?? GameGraphics.Auto;

    public IReadOnlyDictionary<string, int> Options
    {
        get
        {
            try
            {
                var saved = Preferences.GetString(OptionsKey, null);
                return saved is null ? [] : JsonSerializer.Deserialize<Dictionary<string, int>>(saved) ?? [];
            }
            catch (JsonException)
            {
                return new Dictionary<string, int>();
            }
        }
    }

    public void Save(string mode, IReadOnlyDictionary<string, int> options)
    {
        var edit = Preferences.Edit()!;
        edit.PutString(ModeKey, mode);
        edit.PutBoolean(PendingKey, true);
        if (options.Count == 0)
        {
            // Automatic: back to what the game half picks for this device.
            foreach (var key in new[] { OptionsKey, "surfaceHeight", "renderHeight", "halfTextures", "ambientOcclusion" })
                edit.Remove(key);
        }
        else
        {
            edit.PutString(OptionsKey, JsonSerializer.Serialize(options));
            edit.PutInt("surfaceHeight", options["resolution"]);
            edit.PutInt("renderHeight", options["resolution"]);
            edit.PutBoolean("halfTextures", options["textures"] == 0);
            edit.PutBoolean("ambientOcclusion", options["ambientOcclusion"] != 0);
        }
        edit.Commit();
    }
}
