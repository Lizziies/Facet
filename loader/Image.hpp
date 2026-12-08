#pragma once

#include <d3d11.h>

#include <filesystem>

struct Picture {
    ID3D11ShaderResourceView* view = nullptr;
    int width = 0;
    int height = 0;
};

// a png or jpg from a file, or from an RCDATA resource when the file is missing
Picture loadPicture(ID3D11Device* device, const std::filesystem::path& file, int resource);
