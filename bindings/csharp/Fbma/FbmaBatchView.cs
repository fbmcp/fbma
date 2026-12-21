// Copyright (c) 2026 Ioannis Brant-Ioannidis
// SPDX-License-Identifier: MIT

using System.Runtime.CompilerServices;

namespace Fbma;

/// <summary>
/// The raw columns of one batch, for hosts that read batches of several libraries through one view of their own.
/// Raw holds <c>count</c> spans and Attributes <c>attributeTotal</c> key/value span pairs; a span is two uint32,
/// offset then length, and bit 31 of the offset set means the offset is in Heap, else in Base.
/// Valid as long as the batch it came from.
/// </summary>
public readonly unsafe struct FbmaBatchColumns
{
    public nuint Count { get; init; }
    public uint InputIndex { get; init; }
    public long* TimestampsNs { get; init; }
    public ushort* TimeFlags { get; init; }
    public byte* RecordFlags { get; init; }
    public uint* Raw { get; init; }
    public ulong* ByteOffsets { get; init; }
    public ulong* LineNumbers { get; init; }
    public uint* AttrBegin { get; init; }
    public uint* AttrCount { get; init; }
    public uint* Attributes { get; init; }
    public nuint AttributeTotal { get; init; }
    public byte* Base { get; init; }
    public byte* Heap { get; init; }
    /// <summary>One mask per record, or null without match tags.</summary>
    public ulong* Tags { get; init; }
    /// <summary>Explain sessions: ProbeWords words per record, else null.</summary>
    public ulong* Probes { get; init; }
    public int ProbeWords { get; init; }
}

/// <summary>A zero-copy columnar view of one batch of records. Valid as long as the batch it came from.</summary>
public readonly unsafe struct FbmaBatchView
{
    private const uint OwnedBit = 0x8000_0000u;

    private readonly FbmaBatchViewNative _native;
    private readonly ulong* _tags;
    private readonly ulong* _probes;
    private readonly int _probeWords;

    internal FbmaBatchView(FbmaBatchViewNative native, ulong* tags, ulong* probes, int probeWords)
    {
        _native = native;
        _tags = tags;
        _probes = probes;
        _probeWords = probes == null ? 0 : probeWords;
    }

    /// <summary>The raw columns, for hosts with a view of their own.</summary>
    public FbmaBatchColumns Columns => new()
    {
        Count = _native.Count,
        InputIndex = _native.InputIndex,
        TimestampsNs = _native.TimestampsNs,
        TimeFlags = _native.TimeFlags,
        RecordFlags = _native.RecordFlags,
        Raw = (uint*)_native.Raw,
        ByteOffsets = _native.ByteOffsets,
        LineNumbers = _native.LineNumbers,
        AttrBegin = _native.AttrBegin,
        AttrCount = _native.AttrCount,
        Attributes = (uint*)_native.Attributes,
        AttributeTotal = _native.AttributeTotal,
        Base = _native.Base,
        Heap = _native.Heap,
        Tags = _tags,
        Probes = _probes,
        ProbeWords = _probeWords,
    };

    public int Count => checked((int)_native.Count);
    public uint InputIndex => _native.InputIndex;
    public int AttributeTotal => checked((int)_native.AttributeTotal);

    /// <summary>True when the session has match tags, so <see cref="TagMask"/> reads a column.</summary>
    public bool HasTags => _tags != null;

    /// <summary>Which filters record <paramref name="i"/> passed: bit 0 the filter, bit k tag k - 1. 1 without tags.</summary>
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public ulong TagMask(int i) => _tags == null ? 1UL : _tags[i];

    public int ProbeWords => _probeWords;

    public bool ProbePassed(int i, int k)
    {
        if (_probes == null || k < 0 || k / 64 >= _probeWords || (uint)i >= (uint)Count)
        {
            return false;
        }
        return ((_probes[(long)i * _probeWords + k / 64] >> (k % 64)) & 1) != 0;
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public long TimestampNs(int i) => _native.TimestampsNs[i];

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public bool HasTime(int i) => (_native.TimeFlags[i] & 1) != 0;

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public ReadOnlySpan<byte> Raw(int i) => Resolve(_native.Raw[i]);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public int AttrBegin(int i) => (int)_native.AttrBegin[i];

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public int AttrCount(int i) => (int)_native.AttrCount[i];

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public ReadOnlySpan<byte> AttrKey(int attrIdx) => Resolve(_native.Attributes[attrIdx].Key);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public ReadOnlySpan<byte> AttrValue(int attrIdx) => Resolve(_native.Attributes[attrIdx].Value);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private ReadOnlySpan<byte> Resolve(FbmaSpanNative span)
    {
        if (span.Length == 0)
        {
            return default;
        }
        byte* buf = (span.Offset & OwnedBit) != 0 ? _native.Heap : _native.Base;
        return buf is null ? default : new ReadOnlySpan<byte>(buf + (span.Offset & ~OwnedBit), checked((int)span.Length));
    }
}
