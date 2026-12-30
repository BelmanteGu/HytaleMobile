// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

using Avalonia.Headless.XUnit;
using Hyprism.Desktop.Localization;
using Hyprism.Desktop.Platform;
using Hyprism.Desktop.Screens.Settings;
using Xunit;

namespace Hyprism.Desktop.Tests;

public sealed class GameGraphicsSettingsTests
{
    [AvaloniaFact]
    public void ReadyModeSavesItsValuesAndAutomaticSavesNone()
    {
        var store = new Store();
        var page = new GraphicsSettingsViewModel(store, new StringLocalizer("en-US"));

        Assert.False(page.ShowsOptions);

        page.SelectedMode = page.Modes.Single(mode => mode.Value == GameGraphics.Performance);

        Assert.True(page.ShowsOptions);
        Assert.Equal(GameGraphics.Performance, store.Mode);
        Assert.Equal(GameGraphics.Preset(GameGraphics.Performance), store.Options);

        page.SelectedMode = page.Modes.Single(mode => mode.Value == GameGraphics.Auto);

        Assert.Equal(GameGraphics.Auto, store.Mode);
        Assert.Empty(store.Options);
    }

    [AvaloniaFact]
    public void ChangingAnOptionStartsACustomModeFromTheValuesOnScreen()
    {
        var store = new Store();
        var page = new GraphicsSettingsViewModel(store, new StringLocalizer("en-US"));
        page.SelectedMode = page.Modes.Single(mode => mode.Value == GameGraphics.Quality);

        page.Options.Single(option => option.Id == "viewDistance").Select(128);

        Assert.Equal(GameGraphics.Custom, store.Mode);
        Assert.Equal(128, store.Options["viewDistance"]);
        Assert.Equal(GameGraphics.Preset(GameGraphics.Quality)["shadows"], store.Options["shadows"]);

        var reopened = new GraphicsSettingsViewModel(store, new StringLocalizer("en-US"));

        Assert.Equal(GameGraphics.Custom, reopened.SelectedMode.Value);
        Assert.Equal(128, reopened.Options.Single(option => option.Id == "viewDistance").Value);
    }

    [AvaloniaFact]
    public void EveryPresetValueIsOffered()
    {
        foreach (var mode in GameGraphics.Modes.Where(mode => mode != GameGraphics.Auto))
        {
            foreach (var (id, values) in GameGraphics.Options)
                Assert.Contains(GameGraphics.Preset(mode)[id], values);
        }
    }

    private sealed class Store : IGameGraphicsStore
    {
        public string Mode { get; private set; } = GameGraphics.Auto;
        public IReadOnlyDictionary<string, int> Options { get; private set; } = new Dictionary<string, int>();

        public void Save(string mode, IReadOnlyDictionary<string, int> options)
        {
            Mode = mode;
            Options = options;
        }
    }
}
