// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

using Hyprism.Desktop.Platform;

namespace Hyprism.Desktop.Screens.Settings;

public sealed partial class SettingsViewModel
{
    /// <summary>Gets the graphics page, or null where the game keeps these options to itself.</summary>
    public GraphicsSettingsViewModel? Graphics { get; private set; }

    public bool IsGraphics => SelectedCategory == "graphics" && Graphics is not null;

    partial void OnSelectedCategoryChanged(string value) => OnPropertyChanged(nameof(IsGraphics));

    private void AddGraphicsCategory()
    {
        if (PlatformActions.GameGraphics is not { } store)
            return;
        Graphics = new GraphicsSettingsViewModel(store, _localizer);
        Categories.Insert(1, new SettingCategoryViewModel("graphics", _localizer["settings.gameGraphics.title"], "graphics.png"));
    }

    private void RefreshGraphicsLocalization()
    {
        if (Graphics is null)
            return;
        Graphics.RefreshLocalization();
        UpdateCategoryLabel("graphics", _localizer["settings.gameGraphics.title"]);
        UpdateCategoryDescription("graphics", _localizer["settings.gameGraphics.description"]);
    }
}
