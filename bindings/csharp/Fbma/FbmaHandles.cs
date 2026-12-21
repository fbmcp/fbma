// Copyright (c) 2026 Ioannis Brant-Ioannidis
// SPDX-License-Identifier: MIT

using System.Runtime.InteropServices;

namespace Fbma;

internal sealed class FbmaContextHandle() : SafeHandle(0, ownsHandle: true)
{
    public override bool IsInvalid => handle == 0;

    protected override bool ReleaseHandle()
    {
        FbmaNative.fbma_context_destroy(handle);
        return true;
    }
}

internal sealed class FbmaFilterHandle() : SafeHandle(0, ownsHandle: true)
{
    public override bool IsInvalid => handle == 0;

    protected override bool ReleaseHandle()
    {
        FbmaNative.fbma_filter_destroy(handle);
        return true;
    }
}

internal sealed class FbmaSessionHandle() : SafeHandle(0, ownsHandle: true)
{
    public override bool IsInvalid => handle == 0;

    protected override bool ReleaseHandle()
    {
        FbmaNative.fbma_session_destroy(handle);
        return true;
    }
}

internal sealed class FbmaResultsHandle() : SafeHandle(0, ownsHandle: true)
{
    public override bool IsInvalid => handle == 0;

    protected override bool ReleaseHandle()
    {
        FbmaNative.fbma_results_destroy(handle);
        return true;
    }
}

internal static class HandleExtensions
{
    /// <summary>Wraps a raw pointer in a new SafeHandle of type T.</summary>
    public static T Wrap<T>(nint raw) where T : SafeHandle, new()
    {
        var h = new T();
        Marshal.InitHandle(h, raw);
        return h;
    }
}
