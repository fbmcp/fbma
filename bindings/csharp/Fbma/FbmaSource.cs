// Copyright (c) 2026 Ioannis Brant-Ioannidis
// SPDX-License-Identifier: MIT

namespace Fbma;

/// <summary>How the API pages its records. Same values as <c>fbma_paging</c>.</summary>
public enum FbmaPaging
{
    None = 0,
    PageNumber = 1,
    Offset = 2,
    NextToken = 3,
    NextUrl = 4,
    LinkHeader = 5,
}

/// <summary>What a response body holds. Same values as <c>fbma_format</c>.</summary>
public enum FbmaFormat
{
    Json = 0,
    Ndjson = 1,
}

/// <summary>A name and its value: a query parameter, a header, or a field and its JSON pointer.</summary>
public sealed record FbmaNameValue(string Name, string Value);

/// <summary>Where the records come from. Every field of <c>fbma_source</c>; see fbma.h for each.</summary>
public sealed record FbmaSource
{
    public required string Url { get; init; }
    public IReadOnlyList<FbmaNameValue> Query { get; init; } = [];

    /// <summary>Sent to the API only. Values are secrets: fbma never writes them anywhere.</summary>
    public IReadOnlyList<FbmaNameValue> Headers { get; init; } = [];

    /// <summary>Hosts fbma may request ("host", "host:port", "[v6]", "[v6]:port"). Required.</summary>
    public IReadOnlyList<string> AllowedHosts { get; init; } = [];

    /// <summary>Hosts that may also be requested over plain http. Each must be in <see cref="AllowedHosts"/>.</summary>
    public IReadOnlyList<string> HttpHosts { get; init; } = [];

    public string? CaFile { get; init; }

    /// <summary>An http(s) proxy that tunnels every request with CONNECT. Null: none, whatever the environment says.</summary>
    public string? Proxy { get; init; }

    /// <summary>Sent to the proxy only. A secret.</summary>
    public string? ProxyAuthorization { get; init; }

    public FbmaFormat Format { get; init; }

    /// <summary>A JSON pointer to the array of records. Null: the body is the array.</summary>
    public string? Records { get; init; }

    public FbmaPaging Paging { get; init; }
    public string? PagingParam { get; init; }
    public long PagingFirst { get; init; } = 1;
    public string? PagingSizeParam { get; init; }
    public long PagingSize { get; init; }
    public string? PagingTokenPointer { get; init; }

    /// <summary>The attributes to read: a name and a JSON pointer each. Empty: every top-level field.</summary>
    public IReadOnlyList<FbmaNameValue> Fields { get; init; } = [];

    public string? TimeField { get; init; }
    public FbmaTimeUnit TimeUnit { get; init; }
    public int TimeOffsetMinutes { get; init; }
    public string? CursorField { get; init; }
    public string? IdField { get; init; }
    public string? CursorParam { get; init; }
}

/// <summary>Limits of one read. Null keeps fbma's default.</summary>
public sealed record FbmaLimits
{
    public uint? MaxPages { get; init; }
    public ulong? MaxPageBytes { get; init; }
    public ulong? MaxRecords { get; init; }
    public uint? ConnectTimeoutMs { get; init; }
    public uint? RequestTimeoutMs { get; init; }
    public uint? MaxTries { get; init; }
    public uint? MaxRetryWaitMs { get; init; }
    public uint? MaxCursorIds { get; init; }
}
