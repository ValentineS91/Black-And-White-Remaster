using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace ReturnToEden
{
    // .NET Framework ZipArchive does not expose entry CRCs publicly. Read the
    // standard central directory so staged bytes can be checked before restore.
    internal static class ZipIntegrity
    {
        internal static Dictionary<string, uint> ExpectedCrc(FileStream stream)
        {
            long length = stream.Length;
            if (length < 22) throw new InvalidDataException("The backup is not a complete ZIP file.");
            int tailLength = (int)Math.Min(length, 65557);
            byte[] tail = new byte[tailLength]; stream.Position = length - tailLength;
            int read = 0;
            while (read < tail.Length) {
                int count = stream.Read(tail, read, tail.Length - read);
                if (count == 0) throw new InvalidDataException("The backup could not be read completely.");
                read += count;
            }
            int end = -1;
            for (int i = tail.Length - 22; i >= 0; i--)
                if (BitConverter.ToUInt32(tail, i) == 0x06054b50 &&
                    i + 22 + BitConverter.ToUInt16(tail, i + 20) == tail.Length) { end = i; break; }
            if (end < 0) throw new InvalidDataException("The backup's ZIP directory is incomplete.");
            ushort disk = BitConverter.ToUInt16(tail, end + 4), centralDisk = BitConverter.ToUInt16(tail, end + 6);
            ushort diskCount = BitConverter.ToUInt16(tail, end + 8), countEntries = BitConverter.ToUInt16(tail, end + 10);
            uint centralBytes = BitConverter.ToUInt32(tail, end + 12), offset = BitConverter.ToUInt32(tail, end + 16);
            if (disk != 0 || centralDisk != 0 || diskCount != countEntries || countEntries == 65535 ||
                countEntries > 20000 || offset == UInt32.MaxValue || centralBytes == UInt32.MaxValue)
                throw new InvalidDataException("This backup uses an unsupported ZIP layout.");
            long endPosition = length - tailLength + end;
            if ((long)offset + centralBytes != endPosition)
                throw new InvalidDataException("The backup's ZIP directory points outside its expected location.");
            stream.Position = offset;
            Dictionary<string, uint> result = new Dictionary<string, uint>(StringComparer.Ordinal);
            using (BinaryReader reader = new BinaryReader(stream, Encoding.UTF8, true)) {
                for (int i = 0; i < countEntries; i++) {
                    if (stream.Position + 46 > endPosition || reader.ReadUInt32() != 0x02014b50)
                        throw new InvalidDataException("The backup contains a damaged ZIP directory.");
                    reader.ReadUInt16(); reader.ReadUInt16(); ushort flags = reader.ReadUInt16();
                    reader.ReadUInt16(); reader.ReadUInt16(); reader.ReadUInt16();
                    uint crc = reader.ReadUInt32(); reader.ReadUInt32(); reader.ReadUInt32();
                    ushort nameLength = reader.ReadUInt16(), extraLength = reader.ReadUInt16(), commentLength = reader.ReadUInt16();
                    ushort startingDisk = reader.ReadUInt16(); reader.ReadUInt16(); reader.ReadUInt32(); reader.ReadUInt32();
                    if ((flags & 1) != 0 || startingDisk != 0 ||
                        stream.Position + nameLength + extraLength + commentLength > endPosition)
                        throw new InvalidDataException("Encrypted or incomplete ZIP entries cannot be restored.");
                    Encoding encoding = (flags & 0x0800) != 0 ? (Encoding)new UTF8Encoding(false, true) : Encoding.GetEncoding(437);
                    string name = encoding.GetString(reader.ReadBytes(nameLength));
                    if (result.ContainsKey(name)) throw new InvalidDataException("The backup contains duplicate filenames.");
                    result.Add(name, crc); stream.Position += extraLength + commentLength;
                }
                if (stream.Position != endPosition) throw new InvalidDataException("The backup contains unexpected ZIP directory data.");
            }
            stream.Position = 0;
            return result;
        }

        static readonly uint[] Table = CreateTable();
        static uint[] CreateTable()
        {
            uint[] table = new uint[256];
            for (uint i = 0; i < 256; i++) {
                uint value = i;
                for (int bit = 0; bit < 8; bit++) value = (value & 1) == 0 ? value >> 1 : (value >> 1) ^ 0xedb88320;
                table[i] = value;
            }
            return table;
        }
        internal static uint Accumulate(uint value, byte[] buffer, int count)
        { for (int i = 0; i < count; i++) value = Table[(value ^ buffer[i]) & 255] ^ (value >> 8); return value; }
    }
}
