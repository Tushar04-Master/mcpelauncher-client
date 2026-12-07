#pragma once

#include <cstddef>
#include <vector>
#include <unordered_map>
#include <string>

class GLCorePatch {
private:
    static bool enabled;
    // Program handles are small dense ids in practice, so this is indexed by program
    // directly instead of hashing on every glUseProgram. 0 means "no VAO yet".
    static std::vector<unsigned int> vaoMap;
    // The VAO this patch currently has bound. Safe to cache because the game imports
    // no VAO functions at all (verified against libminecraftpe.so) - glLinkProgram and
    // glUseProgram below are the only code that can change the bound vertex array.
    static unsigned int lastBoundVAO;
    static std::pair<int, unsigned int> buffers[2];

    static void (*glGenVertexArrays)(int n, unsigned int *arrays);
    static void (*glBindVertexArray)(unsigned int array);

    static void (*glShaderSource_orig)(unsigned int shader, unsigned int count, const char **string, int *length);
    static void glShaderSource(unsigned int shader, unsigned int count, const char **string, int *length);

    static void (*glLinkProgram_orig)(unsigned int program);
    static void glLinkProgram(unsigned int program);

    static void (*glUseProgram_orig)(unsigned int program);
    static void glUseProgram(unsigned int program);

    static void (*glBindBuffer_orig)(int target, unsigned int buffer);
    static void glBindBuffer(int target, unsigned int buffer);

public:
    static void install(void *handle);

    static void installGL(std::unordered_map<std::string, void *> &overrides, void *(*resolver)(const char *));

    static bool mustUseDesktopGL();
};
