// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

namespace Hyprism.Desktop.Platform;

/// <summary>
/// Reads and writes the graphics options of a game host that keeps its own (Android).
/// </summary>
public interface IGameGraphicsStore
{
    /// <summary>Gets the saved mode, one of <see cref="GameGraphics.Modes"/>.</summary>
    string Mode { get; }

    /// <summary>Gets the saved value of every option, empty in the automatic mode.</summary>
    IReadOnlyDictionary<string, int> Options { get; }

    /// <summary>Saves the mode and its values for the next start of the game.</summary>
    void Save(string mode, IReadOnlyDictionary<string, int> options);
}

/// <summary>
/// The graphics modes and the option values each one stands for.
/// </summary>
public static class GameGraphics
{
    public const string Auto = "auto", Performance = "performance", Balanced = "balanced", Quality = "quality", Custom = "custom";

    public static readonly IReadOnlyList<string> Modes = [Auto, Performance, Balanced, Quality, Custom];

    /// <summary>
    /// Every option with the values it accepts. Resolution is a height in pixels (0: the screen's own),
    /// the view distance is in blocks and the rest are the game's own levels, lowest first.
    /// </summary>
    public static readonly IReadOnlyList<(string Id, int[] Values)> Options =
    [
        ("resolution", [540, 720, 900, 0]),
        ("viewDistance", [64, 96, 128, 192, 256, 384]),
        ("shadows", [0, 1, 2]),
        ("detail", [0, 1, 2, 3, 4]),
        ("water", [0, 1, 2]),
        ("bloom", [0, 1, 2, 3]),
        ("ambientOcclusion", [0, 1]),
        ("antialiasing", [0, 1]),
        ("textures", [0, 1])
    ];

    /// <summary>Gets the values of a mode; the automatic mode leaves them to the game host.</summary>
    public static IReadOnlyDictionary<string, int> Preset(string mode) => mode switch
    {
        Performance => Values(540, 96, 0, 1, 0, 0, 0, 0, 0),
        Quality => Values(0, 192, 2, 3, 2, 1, 1, 1, 1),
        Balanced or Custom => Values(720, 128, 1, 2, 1, 0, 1, 0, 1),
        _ => new Dictionary<string, int>()
    };

    private static Dictionary<string, int> Values(params int[] values)
        => Options.Select((option, index) => (option.Id, Value: values[index]))
            .ToDictionary(option => option.Id, option => option.Value);
}
