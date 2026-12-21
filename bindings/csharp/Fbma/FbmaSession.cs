// Copyright (c) 2026 Ioannis Brant-Ioannidis
// SPDX-License-Identifier: MIT

using System.Runtime.InteropServices;

namespace Fbma;

/// <summary>
/// An API source, a compiled filter and limits. Build it once and read it any number of times.
/// </summary>
public sealed unsafe class FbmaSession : IDisposable
{
    internal FbmaSessionHandle Handle { get; }

    // Kept so the context outlives the session.
    private readonly FbmaContext _context;

    /// <param name="filter">Records that pass are kept. Null keeps every record.</param>
    /// <param name="tags">Match tags: more filters tested next to the filter (at most 63).</param>
    /// <param name="probes">Explain sessions: every record is kept and says which probes it passed.</param>
    public FbmaSession(
        FbmaContext context, FbmaSource source, FbmaLimits? limits = null, FbmaFilter? filter = null,
        IReadOnlyList<FbmaFilter>? tags = null, IReadOnlyList<FbmaFilter>? probes = null, FbmaRawText raw = FbmaRawText.Json)
    {
        ArgumentNullException.ThrowIfNull(context);
        ArgumentNullException.ThrowIfNull(source);
        _context = context;
        using var arena = new Utf8Arena();
        FbmaSourceNative s;
        FbmaNative.fbma_source_init(&s);
        s.Url = arena.Str(source.Url);
        s.Query = Pairs(arena, source.Query, out s.QueryCount);
        s.Headers = Pairs(arena, source.Headers, out s.HeaderCount);
        s.AllowedHosts = arena.StrArray(source.AllowedHosts, out s.AllowedHostCount);
        s.HttpHosts = arena.StrArray(source.HttpHosts, out s.HttpHostCount);
        s.CaFile = arena.Str(source.CaFile);
        s.Proxy = arena.Str(source.Proxy);
        s.ProxyAuthorization = arena.Str(source.ProxyAuthorization);
        s.Format = (int)source.Format;
        s.Records = arena.Str(source.Records);
        s.Paging = (int)source.Paging;
        s.PagingParam = arena.Str(source.PagingParam);
        s.PagingFirst = source.PagingFirst;
        s.PagingSizeParam = arena.Str(source.PagingSizeParam);
        s.PagingSize = source.PagingSize;
        s.PagingTokenPointer = arena.Str(source.PagingTokenPointer);
        s.Fields = Pairs(arena, source.Fields, out s.FieldCount);
        s.TimeField = arena.Str(source.TimeField);
        s.TimeUnit = (int)source.TimeUnit;
        s.TimeOffsetMinutes = source.TimeOffsetMinutes;
        s.CursorField = arena.Str(source.CursorField);
        s.IdField = arena.Str(source.IdField);
        s.CursorParam = arena.Str(source.CursorParam);

        FbmaLimitsNative l;
        FbmaNative.fbma_limits_init(&l);
        if (limits is not null)
        {
            l.MaxPages = limits.MaxPages ?? l.MaxPages;
            l.MaxPageBytes = limits.MaxPageBytes ?? l.MaxPageBytes;
            l.MaxRecords = limits.MaxRecords ?? l.MaxRecords;
            l.ConnectTimeoutMs = limits.ConnectTimeoutMs ?? l.ConnectTimeoutMs;
            l.RequestTimeoutMs = limits.RequestTimeoutMs ?? l.RequestTimeoutMs;
            l.MaxTries = limits.MaxTries ?? l.MaxTries;
            l.MaxRetryWaitMs = limits.MaxRetryWaitMs ?? l.MaxRetryWaitMs;
            l.MaxCursorIds = limits.MaxCursorIds ?? l.MaxCursorIds;
        }

        nint* tagPtrs = Filters(arena, tags, out nuint tagCount);
        nint* probePtrs = Filters(arena, probes, out nuint probeCount);
        int status = FbmaNative.fbma_session_create(
            context.Handle.DangerousGetHandle(), &s, &l, filter is null ? 0 : FbmaFilter.Raw(filter),
            tagPtrs, tagCount, probePtrs, probeCount, (int)raw, out nint session);
        if (status != 0)
        {
            throw new FbmaException((FbmaStatus)status, "fbma_session_create failed");
        }
        Handle = HandleExtensions.Wrap<FbmaSessionHandle>(session);
        GC.KeepAlive(context);
        GC.KeepAlive(filter);
        GC.KeepAlive(tags);
        GC.KeepAlive(probes);
    }

    /// <summary>Reads every page and keeps the batches in the results.</summary>
    /// <param name="after">A cursor token from an earlier read: only records after it.</param>
    public FbmaResults Read(string? after = null, uint inputIndex = 0)
    {
        using var arena = new Utf8Arena();
        FbmaReadRequestNative r = Request(arena, after, inputIndex);
        return new FbmaResults(Wrap(FbmaNative.fbma_session_read(Raw, &r)), this);
    }

    /// <summary>
    /// Reads every page and hands each batch to <paramref name="onBatch"/>, which returns false to stop. The view is
    /// valid during the call only. The results hold the counters and the cursor only. An exception thrown by
    /// <paramref name="onBatch"/> stops the read and is thrown again here.
    /// </summary>
    public FbmaResults ReadEach(Func<FbmaBatchView, bool> onBatch, string? after = null, uint inputIndex = 0)
    {
        ArgumentNullException.ThrowIfNull(onBatch);
        using var arena = new Utf8Arena();
        FbmaReadRequestNative r = Request(arena, after, inputIndex);
        var state = new FbmaBatchCallback.State(onBatch);
        GCHandle handle = GCHandle.Alloc(state);
        nint results;
        try
        {
            results = FbmaNative.fbma_session_read_each(Raw, &r, FbmaBatchCallback.Pointer, GCHandle.ToIntPtr(handle));
        }
        finally
        {
            handle.Free();
        }
        var wrapped = new FbmaResults(Wrap(results), this);
        if (state.Failure is { } failure)
        {
            wrapped.Dispose();
            throw new FbmaException("A batch callback failed", failure);
        }
        return wrapped;
    }

    private static FbmaReadRequestNative Request(Utf8Arena arena, string? after, uint inputIndex)
    {
        FbmaReadRequestNative r;
        FbmaNative.fbma_read_request_init(&r);
        if (after is not null)
        {
            r.After = arena.Str(after);
            r.AfterSize = (nuint)System.Text.Encoding.UTF8.GetByteCount(after);
            r.HasAfter = 1;
        }
        r.InputIndex = inputIndex;
        return r;
    }

    private static FbmaResultsHandle Wrap(nint raw) =>
        raw == 0 ? throw new FbmaException(FbmaStatus.OutOfMemory, "fbma read failed") : HandleExtensions.Wrap<FbmaResultsHandle>(raw);

    private static FbmaNameValueNative* Pairs(Utf8Arena arena, IReadOnlyList<FbmaNameValue>? pairs, out nuint count)
    {
        count = (nuint)(pairs?.Count ?? 0);
        if (pairs is null || pairs.Count == 0)
        {
            return null;
        }
        var array = (FbmaNameValueNative*)arena.Alloc((nuint)(pairs.Count * sizeof(FbmaNameValueNative)));
        for (int i = 0; i < pairs.Count; i++)
        {
            array[i].Name = arena.Str(pairs[i].Name);
            array[i].Value = arena.Str(pairs[i].Value);
        }
        return array;
    }

    private static nint* Filters(Utf8Arena arena, IReadOnlyList<FbmaFilter>? filters, out nuint count)
    {
        count = (nuint)(filters?.Count ?? 0);
        if (filters is null || filters.Count == 0)
        {
            return null;
        }
        var array = (nint*)arena.Alloc((nuint)(filters.Count * sizeof(nint)));
        for (int i = 0; i < filters.Count; i++)
        {
            array[i] = FbmaFilter.Raw(filters[i]);
        }
        return array;
    }

    internal nint Raw
    {
        get
        {
            ObjectDisposedException.ThrowIf(Handle.IsClosed, this);
            return Handle.DangerousGetHandle();
        }
    }

    public void Dispose()
    {
        Handle.Dispose();
        GC.KeepAlive(_context);
    }
}
