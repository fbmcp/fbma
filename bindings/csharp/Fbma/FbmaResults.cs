// Copyright (c) 2026 Ioannis Brant-Ioannidis
// SPDX-License-Identifier: MIT

namespace Fbma;

/// <summary>What a read did, its cursor, and (for <see cref="FbmaSession.Read"/>) its batches.</summary>
public sealed unsafe class FbmaResults : IDisposable
{
    private readonly FbmaResultsHandle _handle;
    private readonly FbmaSession _session;

    internal FbmaResults(FbmaResultsHandle handle, FbmaSession session)
    {
        _handle = handle;
        _session = session;
    }

    /// <summary>The overall status. Results are returned on errors too.</summary>
    public FbmaStatus Status => (FbmaStatus)FbmaNative.fbma_results_status(Raw);

    /// <summary>What went wrong, else "". Never holds a header value or a query string.</summary>
    public string Error
    {
        get
        {
            FbmaStrNative e = FbmaNative.fbma_results_error(Raw);
            return Utf8Arena.Read(e.Data, e.Size);
        }
    }

    /// <summary>The HTTP status of the request that failed, else 0.</summary>
    public int HttpStatus => FbmaNative.fbma_results_http_status(Raw);
    public uint Pages => FbmaNative.fbma_results_pages(Raw);
    public uint Requests => FbmaNative.fbma_results_requests(Raw);
    public ulong Bytes => FbmaNative.fbma_results_bytes(Raw);
    public ulong RecordsSeen => FbmaNative.fbma_results_records_seen(Raw);

    /// <summary>Records at or before the cursor the read started after, dropped.</summary>
    public ulong RecordsOld => FbmaNative.fbma_results_records_old(Raw);
    public ulong RecordsMatched => FbmaNative.fbma_results_records_matched(Raw);
    public ulong RecordsTagged => FbmaNative.fbma_results_records_tagged(Raw);
    public ulong BadTimes => FbmaNative.fbma_results_bad_times(Raw);
    public ulong RecordsWithoutCursor => FbmaNative.fbma_results_records_without_cursor(Raw);

    /// <summary>The token to read after next time, or null (no cursor field, no values, or an unfinished read).</summary>
    public string? Cursor
    {
        get
        {
            FbmaStrNative token;
            return FbmaNative.fbma_results_cursor(Raw, &token) != 0 ? Utf8Arena.Read(token.Data, token.Size) : null;
        }
    }

    public int BatchCount => checked((int)FbmaNative.fbma_results_batch_count(Raw));

    /// <summary>Zero-copy view of batch <paramref name="batchIndex"/>. Valid until these results are disposed.</summary>
    public FbmaBatchView GetBatch(int batchIndex)
    {
        if ((uint)batchIndex >= (uint)BatchCount)
        {
            throw new ArgumentOutOfRangeException(nameof(batchIndex));
        }
        FbmaBatchViewNative native;
        int status = FbmaNative.fbma_results_batch(Raw, (nuint)batchIndex, &native);
        if (status != 0)
        {
            throw new FbmaException((FbmaStatus)status, "fbma_results_batch failed");
        }
        ulong* probes = FbmaNative.fbma_results_batch_probes(Raw, (nuint)batchIndex, out nuint words);
        return new FbmaBatchView(native, FbmaNative.fbma_results_batch_tags(Raw, (nuint)batchIndex), probes, (int)words);
    }

    internal nint Raw
    {
        get
        {
            ObjectDisposedException.ThrowIf(_handle.IsClosed, this);
            return _handle.DangerousGetHandle();
        }
    }

    public void Dispose()
    {
        _handle.Dispose();
        GC.KeepAlive(_session);
    }
}
