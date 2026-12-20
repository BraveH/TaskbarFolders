// Who signed a program or an installer (Authenticode).
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;

// Every DllImport here names a part of Windows: load it from System32, never from beside the program.
[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.System32)]

namespace TbfSettings;

static class Signature
{
    // The signer's name if the file carries a signature that Windows accepts: the file unaltered, the
    // publisher trusted and not revoked. Null otherwise. The name alone, not the whole subject: a
    // renewed certificate may give another address, which must not stop copies from updating.
    public static string? Publisher(string file)
    {
        if (!Verifies(file)) return null;
        try
        {
#pragma warning disable SYSLIB0057  // .NET has no other call that reads an Authenticode signer
            using var signer = X509Certificate.CreateFromSignedFile(file);
#pragma warning restore SYSLIB0057
            using var certificate = new X509Certificate2(signer);
            return certificate.GetNameInfo(X509NameType.SimpleName, forIssuer: false);
        }
        catch (CryptographicException) { return null; }
    }

    static bool Verifies(string file)
    {
        var of = new SignedFile { Size = Marshal.SizeOf<SignedFile>(), Path = file };
        var pointer = Marshal.AllocHGlobal(of.Size);
        try
        {
            Marshal.StructureToPtr(of, pointer, false);
            var data = new TrustData
            {
                Size = Marshal.SizeOf<TrustData>(),
                UiChoice = 2,          // WTD_UI_NONE
                RevocationChecks = 1,  // WTD_REVOKE_WHOLECHAIN
                UnionChoice = 1,       // WTD_CHOICE_FILE
                File = pointer,
                StateAction = 1,       // WTD_STATEACTION_VERIFY
            };
            var action = new Guid("00AAC56B-CD44-11d0-8CC2-00C04FC295EE");  // WINTRUST_ACTION_GENERIC_VERIFY_V2
            var result = WinVerifyTrust(new IntPtr(-1) /* no window */, ref action, ref data);
            data.StateAction = 2;      // WTD_STATEACTION_CLOSE
            _ = WinVerifyTrust(new IntPtr(-1), ref action, ref data);
            return result == 0;
        }
        finally
        {
            Marshal.DestroyStructure<SignedFile>(pointer);
            Marshal.FreeHGlobal(pointer);
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    struct SignedFile  // WINTRUST_FILE_INFO
    {
        public int Size;
        [MarshalAs(UnmanagedType.LPWStr)] public string Path;
        public IntPtr Handle, KnownSubject;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct TrustData  // WINTRUST_DATA
    {
        public int Size;
        public IntPtr PolicyData, SipData;
        public int UiChoice, RevocationChecks, UnionChoice;
        public IntPtr File;
        public int StateAction;
        public IntPtr StateData, UrlReference;
        public int ProviderFlags, UiContext;
        public IntPtr SignatureSettings;
    }

    [DllImport("wintrust.dll")]
    static extern int WinVerifyTrust(IntPtr window, ref Guid action, ref TrustData data);
}
