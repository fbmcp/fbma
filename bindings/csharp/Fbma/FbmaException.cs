// Copyright (c) 2026 Ioannis Brant-Ioannidis
// SPDX-License-Identifier: MIT

namespace Fbma;

/// <summary>An fbma call failed. <see cref="Status"/> is the fbma status code.</summary>
public sealed class FbmaException : Exception
{
    public FbmaException(FbmaStatus status, string message)
        : base($"{message}: {FbmaNative.StatusName((int)status)}")
    {
        Status = status;
    }

    public FbmaException()
    {
    }

    public FbmaException(string message) : base(message)
    {
    }

    public FbmaException(string message, Exception innerException) : base(message, innerException)
    {
    }

    public FbmaStatus Status { get; }
}
