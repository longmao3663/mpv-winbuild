# Windows: libplacebo 7.420.0 source

The Windows 7.420 SDK uses an [upstream development snapshot](https://github.com/haasn/libplacebo/commit/4cae5a1bdc32084b4757eca9906433d56f3aa3d4), not a tagged release or a floating branch.
The source lock records the exact Git commit and five submodules used by the Windows build (demos are disabled).

From the builder repository, with Git and Python 3 on PATH:

```powershell
python hdr210/fetch-libplacebo-420.py ./sources/libplacebo-420
python hdr210/fetch-libplacebo-420.py ./sources/libplacebo-420 --verify-only
```

Download to a new path. The verifier checks the commit, each submodule's pinned gitlink and checked-out revision, and tracked changes. It does not build or install anything.

Use a fresh MinGW UCRT build and SDK prefix. Build libplacebo as a shared release library with Meson, enabling D3D11, Vulkan and OpenGL and disabling demos. Rebuild FFmpeg 9.0.2 (`avfilter-12.dll`), HDR210 and libmpv against the same 7.420 prefix, then verify that those DLLs import `libplacebo-420.dll`, not `libplacebo-387.dll`. Do not drop the new DLL into an older SDK. The separately distributed Windows release recipe remains necessary to reproduce the complete application bundle.

This is opt-in; the existing Windows builder defaults and Linux dependency locks stay unchanged.
