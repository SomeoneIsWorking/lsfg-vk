namespace LsfgVk;

/// <summary>Canonical descriptor layouts for the LSFG shader modules.</summary>
public static class LsfgShaderLayout
{
    private static readonly IReadOnlyDictionary<uint, IReadOnlyList<LsfgDescriptorKind>> Layouts = CreateLayouts();

    /// <summary>Returns the complete set of known module IDs.</summary>
    public static IReadOnlyCollection<uint> ShaderIds => Layouts.Keys.ToArray();

    /// <summary>Looks up the descriptor sequence required by one module.</summary>
    public static bool TryGet(uint shaderId, out IReadOnlyList<LsfgDescriptorKind> layout) =>
        Layouts.TryGetValue(shaderId, out layout!);

    private static IReadOnlyDictionary<uint, IReadOnlyList<LsfgDescriptorKind>> CreateLayouts()
    {
        Dictionary<uint, IReadOnlyList<LsfgDescriptorKind>> layouts = new();
        Add(layouts, 255, UniformSamplerSampledStorage(7));
        Add(layouts, 256, [LsfgDescriptorKind.UniformBuffer, LsfgDescriptorKind.Sampler,
            LsfgDescriptorKind.Sampler, .. Repeat(LsfgDescriptorKind.SampledImage, 5),
            LsfgDescriptorKind.StorageImage]);
        Add(layouts, [290, 291], SamplerSampledStorage());
        Add(layouts, 292, [LsfgDescriptorKind.Sampler, LsfgDescriptorKind.SampledImage,
            LsfgDescriptorKind.StorageImage, LsfgDescriptorKind.StorageImage]);
        Add(layouts, 293, [LsfgDescriptorKind.Sampler, LsfgDescriptorKind.SampledImage,
            LsfgDescriptorKind.SampledImage, LsfgDescriptorKind.StorageImage,
            LsfgDescriptorKind.StorageImage]);
        Add(layouts, 298, [LsfgDescriptorKind.Sampler, .. Repeat(LsfgDescriptorKind.SampledImage, 6),
            LsfgDescriptorKind.StorageImage, LsfgDescriptorKind.StorageImage]);
        Add(layouts, [299, 300, 301], SamplerSampled2Storage2());
        Add(layouts, 302, [LsfgDescriptorKind.UniformBuffer, LsfgDescriptorKind.Sampler,
            LsfgDescriptorKind.SampledImage, LsfgDescriptorKind.SampledImage,
            .. Repeat(LsfgDescriptorKind.StorageImage, 6)]);
        Add(layouts, 280, UniformSampler2SampledStorage(5, 3));
        Add(layouts, 282, SamplerSampledStorage(3, 2));
        Add(layouts, [283, 284], SamplerSampled2Storage2());
        Add(layouts, 285, UniformSampler2SampledStorage(4, 1));
        Add(layouts, 286, SamplerSampledStorage(3, 2));
        Add(layouts, [287, 288], SamplerSampled2Storage2());
        Add(layouts, 289, UniformSampler2SampledStorage(4, 1));
        Add(layouts, 281, UniformSampler2SampledStorage(6, 1));
        Add(layouts, [294, 295, 296], SamplerSampledStorage());
        Add(layouts, 297, UniformSampler2SampledStorage(2, 1));
        return layouts;
    }

    private static IReadOnlyList<LsfgDescriptorKind> SamplerSampledStorage(int sampled = 1, int storage = 1) =>
        [LsfgDescriptorKind.Sampler, .. Repeat(LsfgDescriptorKind.SampledImage, sampled),
            .. Repeat(LsfgDescriptorKind.StorageImage, storage)];

    private static IReadOnlyList<LsfgDescriptorKind> SamplerSampled2Storage2() => SamplerSampledStorage(2, 2);

    private static IReadOnlyList<LsfgDescriptorKind> UniformSampler2SampledStorage(int sampled, int storage) =>
        [LsfgDescriptorKind.UniformBuffer, LsfgDescriptorKind.Sampler, LsfgDescriptorKind.Sampler,
            .. Repeat(LsfgDescriptorKind.SampledImage, sampled),
            .. Repeat(LsfgDescriptorKind.StorageImage, storage)];

    private static IReadOnlyList<LsfgDescriptorKind> UniformSamplerSampledStorage(int storage) =>
        [LsfgDescriptorKind.UniformBuffer, LsfgDescriptorKind.Sampler, LsfgDescriptorKind.SampledImage,
            .. Repeat(LsfgDescriptorKind.StorageImage, storage)];

    private static LsfgDescriptorKind[] Repeat(LsfgDescriptorKind kind, int count)
    {
        LsfgDescriptorKind[] result = new LsfgDescriptorKind[count];
        Array.Fill(result, kind);
        return result;
    }

    private static void Add(Dictionary<uint, IReadOnlyList<LsfgDescriptorKind>> layouts, uint id,
        IReadOnlyList<LsfgDescriptorKind> layout) => layouts.Add(id, layout);

    private static void Add(Dictionary<uint, IReadOnlyList<LsfgDescriptorKind>> layouts, IReadOnlyList<uint> ids,
        IReadOnlyList<LsfgDescriptorKind> layout)
    {
        foreach (uint id in ids)
        {
            Add(layouts, id, layout);
        }
    }
}
