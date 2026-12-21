// Copyright (c) 2026 Ioannis Brant-Ioannidis
// SPDX-License-Identifier: MIT

namespace Fbma;

/// <summary>An fbma context: its license. Sessions are made from it.</summary>
public sealed unsafe class FbmaContext : IDisposable
{
    internal FbmaContextHandle Handle { get; }

    public FbmaContext(string? licensePath = null, string? licenseText = null)
    {
        using var arena = new Utf8Arena();
        FbmaContextOptionsNative native;
        FbmaNative.fbma_context_options_init(&native);
        native.LicensePath = arena.Str(licensePath);
        native.LicenseText = arena.Str(licenseText);
        nint ctx = FbmaNative.fbma_context_create_with(&native);
        if (ctx == 0)
        {
            throw new FbmaException(FbmaStatus.OutOfMemory, "fbma_context_create_with failed");
        }
        Handle = HandleExtensions.Wrap<FbmaContextHandle>(ctx);
    }

    /// <summary>The version of the loaded fbma library.</summary>
    public static string Version => FbmaNative.Version();

    /// <summary>License status details for this context.</summary>
    public FbmaLicenseInfo GetLicenseInfo()
    {
        bool added = false;
        try
        {
            Handle.DangerousAddRef(ref added);
            FbmaLicenseInfoNative native = default;
            native.Size = (uint)sizeof(FbmaLicenseInfoNative);
            int status = FbmaNative.fbma_context_license_info(Handle.DangerousGetHandle(), &native);
            if (status != 0)
            {
                throw new FbmaException((FbmaStatus)status, "fbma_context_license_info failed");
            }
            return ToManaged(&native);
        }
        finally
        {
            if (added) Handle.DangerousRelease();
        }
    }

    /// <summary>Verifies an fbma FBM1 license token offline using fbma's built-in keys.</summary>
    public static FbmaLicenseInfo VerifyLicense(string? token)
    {
        using var arena = new Utf8Arena();
        FbmaLicenseInfoNative native = default;
        native.Size = (uint)sizeof(FbmaLicenseInfoNative);
        int status = FbmaNative.fbma_verify_license(arena.Str(token), &native);
        if (status != 0)
        {
            throw new FbmaException((FbmaStatus)status, "fbma_verify_license failed");
        }
        return ToManaged(&native);
    }

    private static FbmaLicenseInfo ToManaged(FbmaLicenseInfoNative* n) => new(
        (FbmaLicenseState)n->State,
        n->Usable != 0,
        n->InGrace != 0,
        n->ExpiringSoon != 0,
        n->Status,
        n->MaxMajor,
        n->ExpiresAt,
        n->GraceEndsAt,
        Utf8Arena.Read(n->Customer),
        Utf8Arena.Read(n->LicenseId));

    public void Dispose() => Handle.Dispose();
}
