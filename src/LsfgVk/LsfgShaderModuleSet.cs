namespace LsfgVk;

/// <summary>Validated LSFG shader modules keyed by their canonical IDs.</summary>
public sealed class LsfgShaderModuleSet
{
    private readonly IReadOnlyDictionary<uint, byte[]> _modules;

    private LsfgShaderModuleSet(IReadOnlyDictionary<uint, byte[]> modules)
    {
        _modules = modules;
    }

    /// <summary>Returns the validated shader bytecode keyed by module ID.</summary>
    public IReadOnlyDictionary<uint, byte[]> Modules => _modules;

    /// <summary>Validates that every known module is present and non-empty.</summary>
    public static bool TryCreate(IReadOnlyDictionary<uint, byte[]> modules, out LsfgShaderModuleSet? set)
    {
        ArgumentNullException.ThrowIfNull(modules);
        Dictionary<uint, byte[]> selected = new();
        foreach (uint shaderId in LsfgShaderLayout.ShaderIds)
        {
            if (!modules.TryGetValue(shaderId, out byte[]? module) || module.Length == 0)
            {
                set = null;
                return false;
            }

            selected.Add(shaderId, module);
        }

        set = new LsfgShaderModuleSet(selected);
        return true;
    }
}
