// Copyright (c) 2026 Ioannis Brant-Ioannidis
// SPDX-License-Identifier: MIT

// Mirror of fbma's C API (include/fbma/fbma_c.h, include/fbma/types_c.h).
// Field order and types match the C structs exactly. C enums are int.
using System.Runtime.InteropServices;

namespace Fbma;

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct FbmaStrNative
{
    public byte* Data;
    public nuint Size;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct FbmaContextOptionsNative
{
    public byte* LicensePath;
    public byte* LicenseText;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct FbmaLicenseInfoNative
{
    public uint Size;
    public int State;
    public int Usable;
    public int InGrace;
    public int ExpiringSoon;
    public int Status;
    public int MaxMajor;
    public long ExpiresAt;
    public long GraceEndsAt;
    public fixed byte Customer[128];
    public fixed byte LicenseId[64];
}

[StructLayout(LayoutKind.Sequential)]
internal struct FbmaSpanNative
{
    public uint Offset;
    public uint Length;
}

[StructLayout(LayoutKind.Sequential)]
internal struct FbmaAttrSpanNative
{
    public FbmaSpanNative Key;
    public FbmaSpanNative Value;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct FbmaBatchViewNative
{
    public nuint Count;
    public uint InputIndex;
    public long* TimestampsNs;
    public ushort* TimeFlags;
    public byte* RecordFlags;
    public FbmaSpanNative* Raw;
    public ulong* ByteOffsets;
    public ulong* LineNumbers;
    public uint* AttrBegin;
    public uint* AttrCount;
    public FbmaAttrSpanNative* Attributes;
    public nuint AttributeTotal;
    public byte* Base;
    public byte* Heap;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct FbmaNameValueNative
{
    public byte* Name;
    public byte* Value;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct FbmaSourceNative
{
    public byte* Url;
    public FbmaNameValueNative* Query;
    public nuint QueryCount;
    public FbmaNameValueNative* Headers;
    public nuint HeaderCount;
    public byte** AllowedHosts;
    public nuint AllowedHostCount;
    public byte** HttpHosts;
    public nuint HttpHostCount;
    public byte* CaFile;
    public byte* Proxy;
    public byte* ProxyAuthorization;
    public int Format;
    public byte* Records;
    public int Paging;
    public byte* PagingParam;
    public long PagingFirst;
    public byte* PagingSizeParam;
    public long PagingSize;
    public byte* PagingTokenPointer;
    public FbmaNameValueNative* Fields;
    public nuint FieldCount;
    public byte* TimeField;
    public int TimeUnit;
    public int TimeOffsetMinutes;
    public byte* CursorField;
    public byte* IdField;
    public byte* CursorParam;
}

[StructLayout(LayoutKind.Sequential)]
internal struct FbmaLimitsNative
{
    public uint MaxPages;
    public ulong MaxPageBytes;
    public ulong MaxRecords;
    public uint ConnectTimeoutMs;
    public uint RequestTimeoutMs;
    public uint MaxTries;
    public uint MaxRetryWaitMs;
    public uint MaxCursorIds;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct FbmaReadRequestNative
{
    public byte* After;
    public nuint AfterSize;
    public int HasAfter;
    public uint InputIndex;
}

internal static unsafe partial class FbmaNative
{
    private const string Lib = FbmaLibrary.Name;

    static FbmaNative() => FbmaLibrary.Register();

    [LibraryImport(Lib)] internal static partial byte* fbma_version();
    [LibraryImport(Lib)] internal static partial byte* fbma_status_name(int status);

    [LibraryImport(Lib)] internal static partial void fbma_context_options_init(FbmaContextOptionsNative* options);
    [LibraryImport(Lib)] internal static partial nint fbma_context_create_with(FbmaContextOptionsNative* options);
    [LibraryImport(Lib)] internal static partial int fbma_context_license_info(nint ctx, FbmaLicenseInfoNative* info);
    [LibraryImport(Lib)] internal static partial int fbma_verify_license(byte* token, FbmaLicenseInfoNative* info);
    [LibraryImport(Lib)] internal static partial void fbma_context_destroy(nint ctx);

    [LibraryImport(Lib)] internal static partial nint fbma_filter_all();
    [LibraryImport(Lib)] internal static partial nint fbma_filter_none();
    [LibraryImport(Lib)] internal static partial nint fbma_filter_time_range(long fromNs, long toNs);
    [LibraryImport(Lib)] internal static partial nint fbma_filter_text(int textOp, byte* value, nuint valueSize, int caseInsensitive);
    [LibraryImport(Lib)] internal static partial nint fbma_filter_attribute(byte* key, int textOp, byte* value, nuint valueSize, int caseInsensitive);
    [LibraryImport(Lib)] internal static partial nint fbma_filter_regex(byte* key, byte* pattern, int caseInsensitive);
    [LibraryImport(Lib)] internal static partial nint fbma_filter_and(nint a, nint b);
    [LibraryImport(Lib)] internal static partial nint fbma_filter_or(nint a, nint b);
    [LibraryImport(Lib)] internal static partial nint fbma_filter_not(nint a);
    [LibraryImport(Lib)] internal static partial void fbma_filter_destroy(nint f);

    [LibraryImport(Lib)] internal static partial void fbma_session_destroy(nint s);

    [LibraryImport(Lib)] internal static partial int fbma_results_status(nint r);
    [LibraryImport(Lib)] internal static partial FbmaStrNative fbma_results_error(nint r);
    [LibraryImport(Lib)] internal static partial int fbma_results_cursor(nint r, FbmaStrNative* token);
    [LibraryImport(Lib)] internal static partial nuint fbma_results_batch_count(nint r);
    [LibraryImport(Lib)] internal static partial int fbma_results_batch(nint r, nuint batchIndex, FbmaBatchViewNative* outView);
    [LibraryImport(Lib)] internal static partial ulong* fbma_results_batch_tags(nint r, nuint batchIndex);
    [LibraryImport(Lib)] internal static partial ulong* fbma_results_batch_probes(nint r, nuint batchIndex, out nuint words);
    [LibraryImport(Lib)] internal static partial void fbma_results_destroy(nint r);

    internal static string Version() => Utf8Arena.Read(fbma_version());

    internal static string StatusName(int status) => Utf8Arena.Read(fbma_status_name(status));

    [LibraryImport(Lib)] internal static partial void fbma_source_init(FbmaSourceNative* source);
    [LibraryImport(Lib)] internal static partial void fbma_limits_init(FbmaLimitsNative* limits);
    [LibraryImport(Lib)] internal static partial void fbma_read_request_init(FbmaReadRequestNative* request);
    [LibraryImport(Lib)]
    internal static partial int fbma_session_create(
        nint ctx, FbmaSourceNative* source, FbmaLimitsNative* limits, nint filter, nint* tags, nuint tagCount,
        nint* probes, nuint probeCount, int raw, out nint session);
    [LibraryImport(Lib)] internal static partial nint fbma_session_read(nint s, FbmaReadRequestNative* request);
    [LibraryImport(Lib)]
    internal static partial nint fbma_session_read_each(
        nint s, FbmaReadRequestNative* request,
        delegate* unmanaged[Cdecl]<nint, FbmaBatchViewNative*, ulong*, ulong*, nuint, int> fn, nint user);

    [LibraryImport(Lib)] internal static partial int fbma_results_http_status(nint r);
    [LibraryImport(Lib)] internal static partial uint fbma_results_pages(nint r);
    [LibraryImport(Lib)] internal static partial uint fbma_results_requests(nint r);
    [LibraryImport(Lib)] internal static partial ulong fbma_results_bytes(nint r);
    [LibraryImport(Lib)] internal static partial ulong fbma_results_records_seen(nint r);
    [LibraryImport(Lib)] internal static partial ulong fbma_results_records_old(nint r);
    [LibraryImport(Lib)] internal static partial ulong fbma_results_records_matched(nint r);
    [LibraryImport(Lib)] internal static partial ulong fbma_results_records_tagged(nint r);
    [LibraryImport(Lib)] internal static partial ulong fbma_results_bad_times(nint r);
    [LibraryImport(Lib)] internal static partial ulong fbma_results_records_without_cursor(nint r);
}
