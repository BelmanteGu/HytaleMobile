// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

using System.Globalization;
using CommunityToolkit.Mvvm.ComponentModel;
using Hyprism.Desktop.Localization;
using Hyprism.Desktop.Platform;

namespace Hyprism.Desktop.Screens.Settings;

/// <summary>
/// The graphics page: a mode with ready values, or the player's own. Changing any option of a ready
/// mode starts a custom one from its values.
/// </summary>
public sealed partial class GraphicsSettingsViewModel : ObservableObject
{
    // The rest say all there is to say in their name.
    private static readonly HashSet<string> HintedOptions =
        ["resolution", "viewDistance", "shadows", "ambientOcclusion", "textures"];

    private readonly IGameGraphicsStore _store;
    private readonly StringLocalizer _localizer;
    private bool _loading;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowsOptions))]
    [NotifyPropertyChangedFor(nameof(ModeHint))]
    private SettingChoiceViewModel _selectedMode;

    public GraphicsSettingsViewModel(IGameGraphicsStore store, StringLocalizer localizer)
    {
        _store = store;
        _localizer = localizer;
        Modes = GameGraphics.Modes.Select(mode => new SettingChoiceViewModel(mode, mode)).ToArray();
        Options = GameGraphics.Options
            .Select((option, index) => new GraphicsOptionViewModel(
                option.Id, option.Values, index == GameGraphics.Options.Count - 1, OnOptionChanged))
            .ToArray();
        _selectedMode = Modes.FirstOrDefault(mode => mode.Value == store.Mode) ?? Modes[0];
        Show(GameGraphics.Preset(_selectedMode.Value));
        Show(store.Options);
        RefreshLocalization();
    }

    public IReadOnlyList<SettingChoiceViewModel> Modes { get; }
    public IReadOnlyList<GraphicsOptionViewModel> Options { get; }
    public bool ShowsOptions => SelectedMode.Value != GameGraphics.Auto;
    public string ModeHint => _localizer[$"settings.gameGraphics.mode.{SelectedMode.Value}.hint"];
    public string Title => _localizer["settings.gameGraphics.title"];
    public string ModeLabel => _localizer["settings.gameGraphics.mode"];
    public string OptionsTitle => _localizer["settings.gameGraphics.options"];
    public string ApplyHint => _localizer["settings.gameGraphics.applyHint"];

    public void RefreshLocalization()
    {
        foreach (var mode in Modes)
            mode.Display = _localizer[$"settings.gameGraphics.mode.{mode.Value}"];
        foreach (var option in Options)
        {
            option.Label = _localizer[$"settings.gameGraphics.{option.Id}"];
            if (HintedOptions.Contains(option.Id))
                option.Hint = _localizer[$"settings.gameGraphics.{option.Id}.hint"];
            foreach (var choice in option.Choices)
                choice.Display = Describe(option, int.Parse(choice.Value, CultureInfo.InvariantCulture));
        }
        OnPropertyChanged(string.Empty);
    }

    partial void OnSelectedModeChanged(SettingChoiceViewModel value)
    {
        if (_loading || value is null)
            return;
        // A custom mode starts from the values on screen.
        if (value.Value != GameGraphics.Custom)
            Show(GameGraphics.Preset(value.Value));
        Save();
    }

    private void OnOptionChanged()
    {
        if (_loading)
            return;
        _loading = true;
        SelectedMode = Modes.First(mode => mode.Value == GameGraphics.Custom);
        _loading = false;
        Save();
    }

    private void Save()
        => _store.Save(
            SelectedMode.Value,
            ShowsOptions ? Options.ToDictionary(option => option.Id, option => option.Value) : new Dictionary<string, int>());

    private void Show(IReadOnlyDictionary<string, int> values)
    {
        _loading = true;
        foreach (var option in Options)
        {
            if (values.TryGetValue(option.Id, out var value))
                option.Select(value);
        }
        _loading = false;
    }

    private string Describe(GraphicsOptionViewModel option, int value) => option.Id switch
    {
        "resolution" => value == 0 ? _localizer["settings.gameGraphics.level.screen"] : $"{value}p",
        "viewDistance" => _localizer.Format("settings.gameGraphics.blocks", value),
        "ambientOcclusion" or "antialiasing" => _localizer[$"settings.gameGraphics.level.{(value == 0 ? "off" : "on")}"],
        "textures" => _localizer[$"settings.gameGraphics.level.{(value == 0 ? "light" : "full")}"],
        "bloom" => _localizer[$"settings.gameGraphics.level.{(value == 0 ? "off" : Level(value - 1))}"],
        "detail" => _localizer[$"settings.gameGraphics.level.{(value == 0 ? "lowest" : value == 4 ? "maximum" : Level(value - 1))}"],
        _ => _localizer[$"settings.gameGraphics.level.{Level(value)}"]
    };

    private static string Level(int value) => value switch { 0 => "low", 1 => "medium", _ => "high" };
}

/// <summary>
/// One graphics option and the values it can take.
/// </summary>
public sealed partial class GraphicsOptionViewModel : ObservableObject
{
    private readonly Action _changed;

    [ObservableProperty] private SettingChoiceViewModel _selected;
    [ObservableProperty] private string _label = string.Empty;
    [ObservableProperty] private string _hint = string.Empty;

    public GraphicsOptionViewModel(string id, IEnumerable<int> values, bool isLast, Action changed)
    {
        Id = id;
        IsLast = isLast;
        _changed = changed;
        Choices = values
            .Select(value => value.ToString(CultureInfo.InvariantCulture))
            .Select(value => new SettingChoiceViewModel(value, value))
            .ToArray();
        _selected = Choices[0];
    }

    public string Id { get; }
    public bool IsLast { get; }
    public IReadOnlyList<SettingChoiceViewModel> Choices { get; }
    public int Value => int.Parse(Selected.Value, CultureInfo.InvariantCulture);

    /// <summary>Selects a value; one the option does not offer is ignored.</summary>
    public void Select(int value)
        => Selected = Choices.FirstOrDefault(
            choice => choice.Value == value.ToString(CultureInfo.InvariantCulture)) ?? Selected;

    partial void OnSelectedChanged(SettingChoiceViewModel value)
    {
        if (value is not null)
            _changed();
    }
}
