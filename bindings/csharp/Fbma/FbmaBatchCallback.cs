// Copyright (c) 2026 Ioannis Brant-Ioannidis
// SPDX-License-Identifier: MIT

using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Fbma;

/// <summary>Hands each batch of a streaming read to a managed callback.</summary>
internal static unsafe class FbmaBatchCallback
{
    internal sealed class State(Func<FbmaBatchView, bool> onBatch)
    {
        public Func<FbmaBatchView, bool> OnBatch { get; } = onBatch;
        public Exception? Failure { get; set; }
    }

    internal static delegate* unmanaged[Cdecl]<nint, FbmaBatchViewNative*, ulong*, ulong*, nuint, int> Pointer =>
        &OnBatch;

    // An exception may not cross into native code: it is kept and the read stopped, then thrown by the caller.
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnBatch(nint user, FbmaBatchViewNative* view, ulong* tags, ulong* probes, nuint probeWords)
    {
        var state = (State)GCHandle.FromIntPtr(user).Target!;
        try
        {
            return state.OnBatch(new FbmaBatchView(*view, tags, probes, (int)probeWords)) ? 0 : 3;
        }
        catch (Exception ex)
        {
            state.Failure = ex;
            return 3;
        }
    }
}
