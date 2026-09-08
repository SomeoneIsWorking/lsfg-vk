namespace LsfgVk;

/// <summary>Descriptor categories used by the LSFG compute shaders.</summary>
public enum LsfgDescriptorKind
{
    /// <summary>Uniform-buffer descriptor.</summary>
    UniformBuffer,
    /// <summary>Sampler descriptor.</summary>
    Sampler,
    /// <summary>Sampled-image descriptor.</summary>
    SampledImage,
    /// <summary>Storage-image descriptor.</summary>
    StorageImage,
}
