using LsfgVk;
using Xunit;
using System;
using System.Collections.Generic;
using System.Linq;

namespace LsfgVk.Tests;

public sealed class LibraryTests
{
    [Fact]
    public void EdenModuleSetRequiresAllKnownModules()
    {
        Dictionary<uint, byte[]> modules = LsfgShaderLayout.ShaderIds.ToDictionary(id => id, _ => new byte[] { 1 });

        Assert.True(LsfgShaderModuleSet.TryCreate(modules, out LsfgShaderModuleSet? set));
        Assert.NotNull(set);

        modules.Remove(255);
        Assert.False(LsfgShaderModuleSet.TryCreate(modules, out _));
    }

    [Fact]
    public void PacerWarmsBeforeIssuingOutput()
    {
        TimeSpan now = TimeSpan.Zero;
        LsfgFramePacer pacer = new(() => now);

        Assert.False(pacer.Plan(1, 1, 0).Warm);
        now += TimeSpan.FromMilliseconds(16);
        LsfgFramePlan plan = pacer.Plan(1, 1, 0);
        Assert.True(plan.Warm);
        Assert.Equal(1, plan.Generations);
    }
}
