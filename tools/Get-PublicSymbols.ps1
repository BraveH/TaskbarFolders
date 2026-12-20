# Dumps the public symbols of a Windows binary using its matching PDB (via DbgHelp).
# Output, tab-separated: RVA (hex) <tab> undecorated signature <tab> decorated name
# Requires the PDB to be present locally; this script never downloads anything.
param(
    [Parameter(Mandatory)][string]$Binary,
    [Parameter(Mandatory)][string]$PdbDirectory,
    [Parameter(Mandatory)][string]$OutFile
)

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class TbfSymbols
{
    [DllImport("dbghelp.dll")] static extern uint SymSetOptions(uint options);
    [DllImport("dbghelp.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool SymInitializeW(IntPtr process, string searchPath, bool invadeProcess);
    [DllImport("dbghelp.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern ulong SymLoadModuleExW(IntPtr process, IntPtr file, string imageName, string moduleName,
                                         ulong baseOfDll, uint dllSize, IntPtr data, uint flags);
    [DllImport("dbghelp.dll")] static extern bool SymCleanup(IntPtr process);
    delegate bool EnumCallback(IntPtr symbolInfo, uint size, IntPtr context);
    [DllImport("dbghelp.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool SymEnumSymbolsW(IntPtr process, ulong baseOfDll, string mask, EnumCallback cb, IntPtr context);
    [DllImport("dbghelp.dll", CharSet = CharSet.Unicode)]
    static extern uint UnDecorateSymbolNameW(string decorated, StringBuilder output, uint max, uint flags);

    const uint SYMOPT_FAIL_CRITICAL_ERRORS = 0x200, SYMOPT_EXACT_SYMBOLS = 0x400, SYMOPT_PUBLICS_ONLY = 0x4000;

    public static List<string> Dump(string binary, string pdbDirectory)
    {
        var process = (IntPtr)0x7BF;   // any unique token; no real process is inspected
        SymSetOptions(SYMOPT_PUBLICS_ONLY | SYMOPT_EXACT_SYMBOLS | SYMOPT_FAIL_CRITICAL_ERRORS);
        if (!SymInitializeW(process, pdbDirectory, false))
            throw new Exception("SymInitialize failed: " + Marshal.GetLastWin32Error());
        try
        {
            ulong moduleBase = SymLoadModuleExW(process, IntPtr.Zero, binary, null, 0x180000000UL, 0, IntPtr.Zero, 0);
            if (moduleBase == 0) throw new Exception("SymLoadModuleEx failed: " + Marshal.GetLastWin32Error());

            var rows = new List<string>();
            var undecorated = new StringBuilder(4096);
            SymEnumSymbolsW(process, moduleBase, "*", (info, size, ctx) =>
            {
                // SYMBOL_INFOW: Address at offset 56, Name (WCHAR[]) at offset 84.
                ulong address = (ulong)Marshal.ReadInt64(info, 56);
                string name = Marshal.PtrToStringUni(IntPtr.Add(info, 84));
                undecorated.Clear();
                UnDecorateSymbolNameW(name, undecorated, (uint)undecorated.Capacity, 0);
                rows.Add(string.Format("{0:X8}\t{1}\t{2}", address - moduleBase, undecorated, name));
                return true;
            }, IntPtr.Zero);
            return rows;
        }
        finally { SymCleanup(process); }
    }
}
'@

$rows = [TbfSymbols]::Dump($Binary, $PdbDirectory)
[System.IO.File]::WriteAllLines($OutFile, $rows)
"symbols written: $($rows.Count) -> $OutFile"
