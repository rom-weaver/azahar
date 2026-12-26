// Copyright 2022 Citra Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#pragma once

#include <tuple>
#include <vector>
#include "video_core/renderer_opengl/gl_resource_manager.h"

namespace OpenGL {

class Driver;

class OGLStreamBuffer : private NonCopyable {
public:
    explicit OGLStreamBuffer(Driver& driver, GLenum target, GLsizeiptr size,
                             bool prefer_coherent = false);
    ~OGLStreamBuffer();

    GLuint GetHandle() const;
    GLsizeiptr GetSize() const;

    /*
     * Allocates a linear chunk of memory in the GPU buffer with at least "size" bytes
     * and the optional alignment requirement.
     * If the buffer is full, the whole buffer is reallocated which invalidates old chunks.
     * The return values are the pointer to the new chunk, the offset within the buffer,
     * and the invalidation flag for previous chunks.
     * The actual used size must be specified on unmapping the chunk.
     */
    std::tuple<u8*, GLintptr, bool> Map(GLsizeiptr size, GLintptr alignment = 0);

    void Unmap(GLsizeiptr size);

#if defined(__EMSCRIPTEN__)
    /// Replaces the whole buffer with "size" bytes of "data". Draws read the data at offset 0.
    void Upload(const void* data, GLsizeiptr size);
#endif

private:
    OGLBuffer gl_buffer;
    GLenum gl_target;

    bool coherent = false;
    bool persistent = false;

    GLintptr buffer_pos = 0;
    GLsizeiptr buffer_size = 0;
    GLintptr mapped_offset = 0;
    GLsizeiptr mapped_size = 0;
    u8* mapped_ptr = nullptr;
#if defined(__EMSCRIPTEN__)
    // CPU shadow used in place of glMapBufferRange (WebGL2 lacks the
    // unsynchronized/persistent map subset we depend on).
    std::vector<u8> shadow;

    // Every upload replaces the whole buffer, so the driver can hand out fresh storage.
    // Safari runs WebGL on ANGLE's Metal backend. There, changing a part of a buffer that a
    // pending draw reads copies the whole buffer, and a changed uniform buffer is read back and
    // converted to its end on the CPU. A ring buffer of 8 MiB makes that the cost of each draw.
    bool replace_storage = false;
#endif
};

} // namespace OpenGL
