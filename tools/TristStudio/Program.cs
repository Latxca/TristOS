// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// C# SDK & Disk/Texe Tooling for TristOS

using System.Buffers.Binary;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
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
            "inspect-texe" => CmdInspectTexe(args[1..]),
            "mkdisk" => CmdMkDisk(args[1..]),
            "lsdisk" => CmdLsDisk(args[1..]),
            "inspect-ntfs" => CmdInspectNtfs(args[1..]),
            "mkusb-esp" => CmdMkUsbEsp(args[1..]),
            "gen-store" => CmdGenStore(args[1..]),
            "gen-ota" => CmdGenOta(args[1..]),
            "serve" => CmdServe(args[1..]),
            "sha256" => CmdSha256(args[1..]),
            "inspect-cert" => CmdInspectCert(args[1..]),
            _ => PrintUsage()
        };
    }

    private static int PrintUsage()
    {
        Console.WriteLine("TristStudio 4.1 - C# SDK, Disk, Store & OTA Tooling for TristOS");
        Console.WriteLine("Usage:");
        Console.WriteLine("  TristStudio pack-texe <input.bin> <output.texe> [user|daemon|shell|kernel] [entryOffset]");
        Console.WriteLine("  TristStudio inspect-texe <input.texe>");
        Console.WriteLine("  TristStudio mkdisk <output.img> [sizeMiB]");
        Console.WriteLine("  TristStudio lsdisk <disk.img>");
        Console.WriteLine("  TristStudio inspect-ntfs <disk.img> [offsetBytes]");
        Console.WriteLine("  TristStudio mkusb-esp <usbMountOrOutDir> <BOOTX64.EFI> <KERNEL.BIN>");
        Console.WriteLine("  TristStudio gen-store <repoDir>");
        Console.WriteLine("  TristStudio gen-ota <repoDir> <version> <KERNEL.BIN> [BOOTX64.EFI] [channel] [notes]");
        Console.WriteLine("  TristStudio serve <repoDir> [port]");
        Console.WriteLine("  TristStudio sha256 <file>");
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

    private static int CmdInspectTexe(string[] args)
    {
        if (args.Length < 1 || !File.Exists(args[0]))
        {
            Console.Error.WriteLine(".texe file not found.");
            return 1;
        }
        byte[] data = File.ReadAllBytes(args[0]);
        if (data.Length >= TexeHeaderSize &&
            BinaryPrimitives.ReadUInt32LittleEndian(data.AsSpan(0, 4)) == TexeMagic)
        {
            ushort ver = BinaryPrimitives.ReadUInt16LittleEndian(data.AsSpan(4, 2));
            byte sub = data[8];
            uint flags = BinaryPrimitives.ReadUInt32LittleEndian(data.AsSpan(12, 4));
            ulong entry = BinaryPrimitives.ReadUInt64LittleEndian(data.AsSpan(16, 8));
            ulong codeSz = BinaryPrimitives.ReadUInt64LittleEndian(data.AsSpan(32, 8));
            Console.WriteLine($"Binary .texe v{ver}: subsystem={sub}, flags=0x{flags:X8}, entry=0x{entry:X}, codeSize={codeSz} B");
            return 0;
        }
        string text = Encoding.UTF8.GetString(data);
        if (text.StartsWith("TRISTEXE", StringComparison.Ordinal))
        {
            Console.WriteLine("Manifest .texe:");
            Console.WriteLine(text.Replace("\\n", Environment.NewLine));
            return 0;
        }
        Console.Error.WriteLine("Unrecognized .texe format.");
        return 1;
    }

    private static int CmdInspectNtfs(string[] args)
    {
        if (args.Length < 1 || !File.Exists(args[0]))
        {
            Console.Error.WriteLine("Disk image not found.");
            return 1;
        }
        long offset = args.Length > 1 && long.TryParse(args[1], out var o) ? o : 0;
        using var fs = File.OpenRead(args[0]);
        fs.Seek(offset, SeekOrigin.Begin);
        byte[] bs = new byte[512];
        if (fs.Read(bs, 0, 512) != 512)
        {
            Console.Error.WriteLine("Failed reading 512-byte boot sector.");
            return 1;
        }
        string oem = Encoding.ASCII.GetString(bs, 3, 8);
        if (oem != "NTFS    ")
        {
            Console.Error.WriteLine($"Not an NTFS boot sector (OEM='{oem}').");
            return 1;
        }
        ushort bps = BinaryPrimitives.ReadUInt16LittleEndian(bs.AsSpan(11, 2));
        byte spc = bs[13];
        long totalSec = BinaryPrimitives.ReadInt64LittleEndian(bs.AsSpan(40, 8));
        long mftLcn = BinaryPrimitives.ReadInt64LittleEndian(bs.AsSpan(48, 8));
        ulong serial = BinaryPrimitives.ReadUInt64LittleEndian(bs.AsSpan(72, 8));
        Console.WriteLine($"NTFS Boot Sector @ offset {offset}:");
        Console.WriteLine($"  SectorSize   : {bps} B");
        Console.WriteLine($"  ClusterSize  : {bps * spc} B ({spc} sectors)");
        Console.WriteLine($"  TotalSectors : {totalSec} ({(totalSec * bps) / (1024 * 1024)} MiB)");
        Console.WriteLine($"  $MFT LCN     : {mftLcn}");
        Console.WriteLine($"  VolumeSerial : 0x{serial:X16}");
        return 0;
    }

    private static int CmdMkUsbEsp(string[] args)
    {
        if (args.Length < 3 || !File.Exists(args[1]) || !File.Exists(args[2]))
        {
            Console.Error.WriteLine("Expected <outRootDir> <BOOTX64.EFI> <KERNEL.BIN>");
            return 1;
        }
        string root = args[0];
        string efiBootDir = Path.Combine(root, "EFI", "BOOT");
        string efiTristDir = Path.Combine(root, "EFI", "TRISTOS");
        Directory.CreateDirectory(efiBootDir);
        Directory.CreateDirectory(efiTristDir);
        File.Copy(args[1], Path.Combine(efiBootDir, "BOOTX64.EFI"), overwrite: true);
        File.Copy(args[2], Path.Combine(efiTristDir, "KERNEL.BIN"), overwrite: true);
        Console.WriteLine($"Staged UEFI USB tree in {root}: EFI/BOOT/BOOTX64.EFI + EFI/TRISTOS/KERNEL.BIN");
        return 0;
    }

    private static int CmdSha256(string[] args)
    {
        if (args.Length < 1 || !File.Exists(args[0]))
        {
            Console.Error.WriteLine("File not found.");
            return 1;
        }
        using var fs = File.OpenRead(args[0]);
        byte[] hash = SHA256.HashData(fs);
        Console.WriteLine($"{Convert.ToHexString(hash).ToLowerInvariant()}  {args[0]}");
        return 0;
    }

    private static string FileSha256Hex(string path)
    {
        using var fs = File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(fs)).ToLowerInvariant();
    }

    private static int CmdGenStore(string[] args)
    {
        if (args.Length < 1)
        {
            Console.Error.WriteLine("Expected <repoDir>");
            return 1;
        }
        string repoDir = Path.GetFullPath(args[0]);
        string pkgDir = Path.Combine(repoDir, "store", "pkgs");
        Directory.CreateDirectory(pkgDir);

        var sb = new StringBuilder();
        sb.AppendLine("# TristOS Store Catalog v1");
        foreach (string pkgFile in Directory.GetFiles(pkgDir, "*.texe").OrderBy(f => f, StringComparer.OrdinalIgnoreCase))
        {
            string id = Path.GetFileNameWithoutExtension(pkgFile);
            string kind = id.Contains("game", StringComparison.OrdinalIgnoreCase) ||
                          id.Contains("inv", StringComparison.OrdinalIgnoreCase)
                ? "game"
                : "app";
            var fi = new FileInfo(pkgFile);
            string sha = FileSha256Hex(pkgFile);
            sb.AppendLine($"ITEM|id={id}|type={kind}|ver=1.0|size={fi.Length}|sha256={sha}|url=/store/pkgs/{Path.GetFileName(pkgFile)}|title={id}|desc=Trist Store package");
        }

        string catalogPath = Path.Combine(repoDir, "store", "catalog.idx");
        File.WriteAllText(catalogPath, sb.ToString(), new UTF8Encoding(false));
        Console.WriteLine($"Generated Trist Store catalog: {catalogPath}");
        return 0;
    }

    private static int CmdGenOta(string[] args)
    {
        if (args.Length < 3 || !File.Exists(args[2]))
        {
            Console.Error.WriteLine("Expected <repoDir> <version> <KERNEL.BIN> [BOOTX64.EFI] [channel] [notes]");
            return 1;
        }
        string repoDir = Path.GetFullPath(args[0]);
        string ver = args[1];
        string kernelSrc = args[2];
        string? efiSrc = args.Length > 3 && File.Exists(args[3]) ? args[3] : null;
        string channel = args.Length > 4 ? args[4] : "stable";
        string notes = args.Length > 5 ? args[5] : $"TristOS {ver} OTA release";

        string[] verNums = ver.Split(' ')[0].Split('.');
        int maj = verNums.Length > 0 && int.TryParse(verNums[0], out var mj) ? mj : 4;
        int min = verNums.Length > 1 && int.TryParse(verNums[1], out var mn) ? mn : 2;
        int pat = verNums.Length > 2 && int.TryParse(verNums[2], out var pt) ? pt : 0;

        string otaDir = Path.Combine(repoDir, "ota");
        string verDirName = $"{maj}.{min}.{pat}";
        string verDir = Path.Combine(otaDir, verDirName);
        Directory.CreateDirectory(verDir);

        string dstKernel = Path.Combine(verDir, "KERNEL.BIN");
        File.Copy(kernelSrc, dstKernel, overwrite: true);
        var kInfo = new FileInfo(dstKernel);
        string kSha = FileSha256Hex(dstKernel);

        var sb = new StringBuilder();
        sb.AppendLine($"VERSION={ver}");
        sb.AppendLine($"MAJOR={maj}");
        sb.AppendLine($"MINOR={min}");
        sb.AppendLine($"PATCH={pat}");
        sb.AppendLine($"CHANNEL={channel}");
        sb.AppendLine($"KERNEL_URL=/ota/{verDirName}/KERNEL.BIN");
        sb.AppendLine($"KERNEL_SIZE={kInfo.Length}");
        sb.AppendLine($"KERNEL_SHA256={kSha}");

        if (efiSrc != null)
        {
            string dstEfi = Path.Combine(verDir, "BOOTX64.EFI");
            File.Copy(efiSrc, dstEfi, overwrite: true);
            var eInfo = new FileInfo(dstEfi);
            string eSha = FileSha256Hex(dstEfi);
            sb.AppendLine($"EFI_URL=/ota/{verDirName}/BOOTX64.EFI");
            sb.AppendLine($"EFI_SIZE={eInfo.Length}");
            sb.AppendLine($"EFI_SHA256={eSha}");
        }
        sb.AppendLine($"NOTES={notes}");

        string manifestPath = Path.Combine(otaDir, "latest.ini");
        File.WriteAllText(manifestPath, sb.ToString(), new UTF8Encoding(false));
        Console.WriteLine($"Generated OTA manifest: {manifestPath} (v{maj}.{min}.{pat})");
        return 0;
    }

    private static int CmdServe(string[] args)
    {
        if (args.Length < 1)
        {
            Console.Error.WriteLine("Expected <repoDir> [port]");
            return 1;
        }
        string repoRoot = Path.GetFullPath(args[0]);
        Directory.CreateDirectory(repoRoot);
        int port = args.Length > 1 && int.TryParse(args[1], out var p) ? p : 8080;

        var listener = new TcpListener(IPAddress.Any, port);
        listener.Start();
        Console.WriteLine($"Trist Store & OTA HTTP Server listening on http://0.0.0.0:{port}/ (root={repoRoot})");

        while (true)
        {
            using TcpClient client = listener.AcceptTcpClient();
            using NetworkStream stream = client.GetStream();
            byte[] reqBuf = new byte[2048];
            int r = stream.Read(reqBuf, 0, reqBuf.Length);
            if (r <= 0) continue;

            string reqText = Encoding.ASCII.GetString(reqBuf, 0, r);
            string firstLine = reqText.Split('\n')[0].Trim();
            string[] parts = firstLine.Split(' ');
            string urlPath = parts.Length >= 2 ? parts[1] : "/";
            int q = urlPath.IndexOf('?');
            if (q >= 0) urlPath = urlPath[..q];
            urlPath = urlPath.TrimStart('/').Replace('/', Path.DirectorySeparatorChar);
            if (string.IsNullOrEmpty(urlPath)) urlPath = Path.Combine("store", "catalog.idx");

            string fullPath = Path.GetFullPath(Path.Combine(repoRoot, urlPath));
            if (!fullPath.StartsWith(repoRoot, StringComparison.Ordinal) || !File.Exists(fullPath))
            {
                byte[] nf = Encoding.ASCII.GetBytes("HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\nConnection: close\r\n\r\nNot Found");
                stream.Write(nf, 0, nf.Length);
                continue;
            }

            byte[] payload = File.ReadAllBytes(fullPath);
            string hdr = $"HTTP/1.1 200 OK\r\nContent-Length: {payload.Length}\r\nConnection: close\r\n\r\n";
            byte[] hdrBytes = Encoding.ASCII.GetBytes(hdr);
            stream.Write(hdrBytes, 0, hdrBytes.Length);
            stream.Write(payload, 0, payload.Length);
            Console.WriteLine($"200 GET /{urlPath.Replace(Path.DirectorySeparatorChar, '/')} ({payload.Length} B)");
        }
    }
}
