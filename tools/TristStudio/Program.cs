// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// C# SDK & Disk/Texe Tooling for TristOS

using System.Buffers.Binary;
using System.Security.Cryptography.X509Certificates;
using System.Text;

namespace TristStudio;

internal static class Program
{
    private const uint TexeMagic = 0x45584554; // "TEXE"
    private const ushort TexeVersion1 = 1;
    private const int TexeHeaderSize = 56;

    private const uint FsVolumeMagic = 0x54525354; // "TRST"
    private const int MaxFileRecords = 256;
    private const int FileRecordSize = 144;
    private const int SigOffset = 108;
    private const int SigSize = 32;
    private const int ImageHeaderSize = 24;
    private const ulong DefaultDataStartOffset = 32 + (FileRecordSize * MaxFileRecords) + 512;

    public static int Main(string[] args)
    {
        if (args.Length == 0)
        {
            PrintUsage();
            return 1;
        }

        return args[0].ToLowerInvariant() switch
        {
            "pack-texe" => CmdPackTexe(args[1..]),
            "mkdisk" => CmdMkDisk(args[1..]),
            "lsdisk" => CmdLsDisk(args[1..]),
            "inspect-cert" => CmdInspectCert(args[1..]),
            _ => PrintUsage()
        };
    }

    private static int PrintUsage()
    {
        Console.WriteLine("TristStudio - C# Tooling for TristOS");
        Console.WriteLine("Usage:");
        Console.WriteLine("  TristStudio pack-texe <input.bin> <output.texe> [user|daemon|shell|kernel] [entryOffset]");
        Console.WriteLine("  TristStudio mkdisk <output.img> [sizeMiB]");
        Console.WriteLine("  TristStudio lsdisk <disk.img>");
        Console.WriteLine("  TristStudio inspect-cert <cert.pem>");
        return 1;
    }

    private static int CmdPackTexe(string[] args)
    {
        if (args.Length < 2)
        {
            Console.Error.WriteLine("Expected <input.bin> <output.texe>");
            return 1;
        }

        byte[] code = File.ReadAllBytes(args[0]);
        byte subsystem = (args.Length > 2 ? args[2].ToLowerInvariant() : "user") switch
        {
            "kernel" => 1,
            "daemon" => 2,
            "shell" => 3,
            _ => 4
        };
        ulong entryOffset = args.Length > 3 && ulong.TryParse(args[3], out var eo) ? eo : 0;
        uint flags = subsystem == 4 ? 0x04u : 0x01u; // UserMode or SystemSealed

        byte[] output = new byte[TexeHeaderSize + code.Length];
        Span<byte> hdr = output.AsSpan(0, TexeHeaderSize);
        BinaryPrimitives.WriteUInt32LittleEndian(hdr[0..4], TexeMagic);
        BinaryPrimitives.WriteUInt16LittleEndian(hdr[4..6], TexeVersion1);
        BinaryPrimitives.WriteUInt16LittleEndian(hdr[6..8], TexeHeaderSize);
        hdr[8] = subsystem;
        BinaryPrimitives.WriteUInt32LittleEndian(hdr[12..16], flags);
        BinaryPrimitives.WriteUInt64LittleEndian(hdr[16..24], entryOffset);
        BinaryPrimitives.WriteUInt64LittleEndian(hdr[24..32], TexeHeaderSize);
        BinaryPrimitives.WriteUInt64LittleEndian(hdr[32..40], (ulong)code.Length);
        BinaryPrimitives.WriteUInt64LittleEndian(hdr[40..48], 0);
        BinaryPrimitives.WriteUInt64LittleEndian(hdr[48..56], 16384);
        code.CopyTo(output, TexeHeaderSize);

        File.WriteAllBytes(args[1], output);
        Console.WriteLine($"Packed {args[1]} ({output.Length} bytes, subsystem={subsystem}, entry=0x{entryOffset:X})");
        return 0;
    }

    private static void StampSignature(Span<byte> rec)
    {
        rec.Slice(SigOffset, SigSize).Clear();
        byte acc = 0x5A;
        for (int i = 0; i < SigOffset; i++)
        {
            acc = (byte)(((acc << 3) | (acc >> 5)) ^ rec[i]);
        }
        for (int i = 0; i < SigSize; i++)
        {
            rec[SigOffset + i] = (byte)(acc ^ ((i * 17 + 0x3C) & 0xFF));
        }
    }

    private static bool VerifySignature(ReadOnlySpan<byte> rec)
    {
        byte acc = 0x5A;
        for (int i = 0; i < SigOffset; i++)
        {
            acc = (byte)(((acc << 3) | (acc >> 5)) ^ rec[i]);
        }
        for (int i = 0; i < SigSize; i++)
        {
            if (rec[SigOffset + i] != (byte)(acc ^ ((i * 17 + 0x3C) & 0xFF)))
            {
                return false;
            }
        }
        return true;
    }

    private static void WriteRecord(
        Span<byte> table,
        int slot,
        uint inode,
        uint parentInode,
        byte type,
        string name,
        ulong sizeBytes = 0,
        ulong dataOffset = 0,
        bool sealedFile = false)
    {
        Span<byte> rec = table.Slice(slot * FileRecordSize, FileRecordSize);
        rec.Clear();
        BinaryPrimitives.WriteUInt32LittleEndian(rec[0..4], inode);
        BinaryPrimitives.WriteUInt32LittleEndian(rec[4..8], parentInode);
        rec[8] = type; // 1=File, 2=Directory
        BinaryPrimitives.WriteUInt16LittleEndian(rec[10..12], 1);
        BinaryPrimitives.WriteUInt32LittleEndian(rec[12..16], 0);
        BinaryPrimitives.WriteUInt32LittleEndian(rec[16..20], 2);
        BinaryPrimitives.WriteUInt64LittleEndian(rec[24..32], sizeBytes);
        BinaryPrimitives.WriteUInt64LittleEndian(rec[32..40], dataOffset);
        rec[40] = 1; // world_readable
        rec[41] = (byte)(sealedFile ? 1 : 0);
        rec[42] = 0; // encrypted
        rec[43] = 1; // in_use
        byte[] nameBytes = Encoding.ASCII.GetBytes(name);
        nameBytes.AsSpan(0, Math.Min(nameBytes.Length, 63)).CopyTo(rec.Slice(44, 64));
        StampSignature(rec);
    }

    private static int CmdMkDisk(string[] args)
    {
        if (args.Length < 1)
        {
            Console.Error.WriteLine("Expected <output.img> [sizeMiB]");
            return 1;
        }
        int sizeMiB = args.Length > 1 && int.TryParse(args[1], out var mb) ? Math.Clamp(mb, 2, 512) : 16;
        byte[] disk = new byte[sizeMiB * 1024 * 1024];

        Span<byte> table = disk.AsSpan(ImageHeaderSize, FileRecordSize * MaxFileRecords);
        uint nextInode = 1;
        int slot = 0;

        uint rootInode = nextInode++;
        WriteRecord(table, slot++, rootInode, 0, 2, "/");
        uint tristosInode = nextInode++;
        WriteRecord(table, slot++, tristosInode, rootInode, 2, "TristOS");
        WriteRecord(table, slot++, nextInode++, tristosInode, 2, "System504");
        WriteRecord(table, slot++, nextInode++, tristosInode, 2, "Drivers");
        WriteRecord(table, slot++, nextInode++, tristosInode, 2, "Config");
        WriteRecord(table, slot++, nextInode++, tristosInode, 2, "Temp");
        WriteRecord(table, slot++, nextInode++, tristosInode, 2, "Logs");
        WriteRecord(table, slot++, nextInode++, rootInode, 2, "Programs");
        uint progDataInode = nextInode++;
        WriteRecord(table, slot++, progDataInode, rootInode, 2, "ProgramData");
        uint sharedInode = nextInode++;
        WriteRecord(table, slot++, sharedInode, progDataInode, 2, "Shared");
        WriteRecord(table, slot++, nextInode++, rootInode, 2, "Users");

        byte[] helloTxt = Encoding.ASCII.GetBytes("Pre-populated from TristStudio C# SDK!\n");
        ulong dataCursor = DefaultDataStartOffset;
        helloTxt.CopyTo(disk, (int)dataCursor);
        WriteRecord(table, slot++, nextInode++, sharedInode, 1, "studio_note.txt", (ulong)helloTxt.Length, dataCursor);
        dataCursor += (ulong)helloTxt.Length;

        Span<byte> hdr = disk.AsSpan(0, ImageHeaderSize);
        BinaryPrimitives.WriteUInt32LittleEndian(hdr[0..4], FsVolumeMagic);
        BinaryPrimitives.WriteUInt32LittleEndian(hdr[4..8], nextInode);
        BinaryPrimitives.WriteUInt32LittleEndian(hdr[8..12], (uint)slot);
        BinaryPrimitives.WriteUInt32LittleEndian(hdr[12..16], 0);
        BinaryPrimitives.WriteUInt64LittleEndian(hdr[16..24], dataCursor);

        File.WriteAllBytes(args[0], disk);
        Console.WriteLine($"Created TristFS ATA image {args[0]} ({sizeMiB} MiB, {slot} records)");
        return 0;
    }

    private static int CmdLsDisk(string[] args)
    {
        if (args.Length < 1 || !File.Exists(args[0]))
        {
            Console.Error.WriteLine("Disk image not found.");
            return 1;
        }
        byte[] disk = File.ReadAllBytes(args[0]);
        uint magic = BinaryPrimitives.ReadUInt32LittleEndian(disk.AsSpan(0, 4));
        if (magic != FsVolumeMagic)
        {
            Console.Error.WriteLine($"Invalid TristFS magic: 0x{magic:X8}");
            return 1;
        }
        uint count = BinaryPrimitives.ReadUInt32LittleEndian(disk.AsSpan(8, 4));
        Console.WriteLine($"TristFS Volume (records={count}):");

        for (int i = 0; i < MaxFileRecords; i++)
        {
            ReadOnlySpan<byte> rec = disk.AsSpan(ImageHeaderSize + i * FileRecordSize, FileRecordSize);
            if (rec[43] == 0) continue;
            uint inode = BinaryPrimitives.ReadUInt32LittleEndian(rec[0..4]);
            uint parent = BinaryPrimitives.ReadUInt32LittleEndian(rec[4..8]);
            byte type = rec[8];
            ulong size = BinaryPrimitives.ReadUInt64LittleEndian(rec[24..32]);
            int nul = rec.Slice(44, 64).IndexOf((byte)0);
            string name = Encoding.ASCII.GetString(rec.Slice(44, nul >= 0 ? nul : 64));
            bool sigOk = VerifySignature(rec);
            Console.WriteLine($"  inode={inode,3} parent={parent,3} {(type == 2 ? "<DIR> " : "<FILE>")} {size,8} B  sig={(sigOk ? "OK" : "BAD")}  {name}");
        }
        return 0;
    }

    private static int CmdInspectCert(string[] args)
    {
        if (args.Length < 1 || !File.Exists(args[0]))
        {
            Console.Error.WriteLine("Certificate file not found.");
            return 1;
        }
        using var cert = X509Certificate2.CreateFromPemFile(args[0]);
        Console.WriteLine($"Subject    : {cert.Subject}");
        Console.WriteLine($"Issuer     : {cert.Issuer}");
        Console.WriteLine($"Serial     : {cert.SerialNumber}");
        Console.WriteLine($"NotBefore  : {cert.NotBefore:u}");
        Console.WriteLine($"NotAfter   : {cert.NotAfter:u}");
        Console.WriteLine($"Thumbprint : {cert.Thumbprint}");
        return 0;
    }
}
