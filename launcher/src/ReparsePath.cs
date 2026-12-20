using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;

namespace ReturnToEden
{
    internal struct ReparseMetadata
    {
        internal readonly FileAttributes Attributes;
        internal readonly uint Tag;
        internal ReparseMetadata(FileAttributes attributes, uint tag)
        { Attributes = attributes; Tag = tag; }
    }

    internal static class ReparsePath
    {
        // The cloud family is not a name surrogate. Constants verified against
        // Windows SDK 10.0.26100.0 winnt.h; every other reparse type stays denied.
        // https://learn.microsoft.com/windows/win32/fileio/reparse-point-tags
        // https://learn.microsoft.com/openspecs/windows_protocols/ms-fscc/c8e77b37-3909-4fe6-a4ea-2b9d423b1ee4
        internal static bool IsExactCloudTag(uint tag)
        { return (tag & 0x20000000u) == 0 && (tag & 0xffff0fffu) == 0x9000001au; }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct FindData
        {
            internal uint Attributes;
            internal uint CreationLow, CreationHigh, AccessLow, AccessHigh, WriteLow, WriteHigh;
            internal uint SizeHigh, SizeLow, Reserved0, Reserved1;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] internal string Name;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 14)] internal string AlternateName;
        }
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
        static extern IntPtr FindFirstFileW(string path, out FindData data);
        [DllImport("kernel32.dll", ExactSpelling = true, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        static extern bool FindClose(IntPtr handle);

        static ReparseMetadata ReadMetadata(string full)
        {
            string native = full.StartsWith(@"\\?\", StringComparison.Ordinal) ? full :
                full.StartsWith(@"\\", StringComparison.Ordinal) ? @"\\?\UNC\" + full.Substring(2) : @"\\?\" + full;
            FindData data;
            IntPtr handle = FindFirstFileW(native, out data);
            if (handle == new IntPtr(-1)) throw new Win32Exception(Marshal.GetLastWin32Error());
            try { return new ReparseMetadata((FileAttributes)data.Attributes, data.Reserved0); }
            finally { FindClose(handle); }
        }

        internal static void RejectLink(string path)
        { RejectLink(path, File.GetAttributes, ReadMetadata); }

        // Local delegates let fixture tests exercise attribute races and metadata
        // failures without installing a filter driver or creating real links.
        internal static void RejectLink(string path, Func<string, FileAttributes> attributes,
            Func<string, ReparseMetadata> metadata)
        {
            string full = Path.GetFullPath(path);
            FileAttributes before;
            try { before = attributes(full); }
            catch (FileNotFoundException) { return; } // A new restore target is allowed.
            catch (DirectoryNotFoundException) { return; }
            catch (Exception error) {
                throw new InvalidDataException("The file or folder could not be checked safely: " + full, error);
            }
            if ((before & FileAttributes.ReparsePoint) == 0) return;
            ReparseMetadata observed;
            try { observed = metadata(full); }
            catch (Exception error) {
                throw new InvalidDataException("The file or folder could not be checked safely: " + full, error);
            }
            if ((observed.Attributes & FileAttributes.ReparsePoint) == 0)
                throw new InvalidDataException("The file or folder changed while it was being checked: " + full);
            if (!IsExactCloudTag(observed.Tag))
                throw new InvalidDataException("A linked or unsupported file or folder cannot be used: " + full);
        }
    }
}
