// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

namespace Hyprism.Core.Game;

/// <summary>
/// Thrown when a full download is unavailable and the mirror supports differential patches.
/// </summary>
internal class MirrorDiffRequiredException : Exception
{
    public int TargetVersion { get; }
    public MirrorDiffRequiredException(int targetVersion) : base("Mirror requires a differential download")
    {
        TargetVersion = targetVersion;
    }
}

internal class MirrorBootstrapRequiredException : Exception
{
    public int TargetVersion { get; }

    public MirrorBootstrapRequiredException(int targetVersion, string message) : base(message)
    {
        TargetVersion = targetVersion;
    }
}
