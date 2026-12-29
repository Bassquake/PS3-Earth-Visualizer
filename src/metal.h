// Turns a shader for Vulkan (SPIR-V) into one for Apple's Metal, when the program starts. That way a Mac can use the same
// ps3-earth-android.dat as other devices. Included by main.cpp when EARTH_METAL is set.

#pragma once

#include <spirv_msl.hpp>

// The entry point is called main0 in the result, because Metal does not allow main.
inline std::string toMetal(const std::string& spirv, bool vertex)
{
    std::vector<uint32_t> words(spirv.size() / 4);
    std::memcpy(words.data(), spirv.data(), words.size() * 4);
    spirv_cross::CompilerMSL compiler(std::move(words));
    spirv_cross::CompilerMSL::Options options = compiler.get_msl_options();
    options.platform = spirv_cross::CompilerMSL::Options::macOS;
    options.set_msl_version(2, 1);
    compiler.set_msl_options(options);

    // Where SDL puts things for Metal, by the sets that it wants for Vulkan: see SDL_CreateGPUShader in SDL_gpu.h.
    spirv_cross::MSLResourceBinding place;
    place.stage = vertex ? spv::ExecutionModelVertex : spv::ExecutionModelFragment;
    for (uint32_t i = 0; i < 16; i++)   // textures, each with its sampler
    {
        place.desc_set = vertex ? 0 : 2;
        place.binding = place.msl_texture = place.msl_sampler = i;
        compiler.add_msl_resource_binding(place);
    }
    place.desc_set = vertex ? 1 : 3;    // the uniforms
    place.binding = place.msl_buffer = place.msl_texture = place.msl_sampler = 0;
    compiler.add_msl_resource_binding(place);
    return compiler.compile();
}
