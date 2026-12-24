// Your game packages → the ExeFS and RomFS: game_extract <prod.keys> <output folder> <package>...   (tools/game_extract.sh builds and runs it)
//
// Packages: the base game and its updates as .nsp or .xci, told apart by their contents. A file over 4 GiB is on the SD card as a folder of parts
// named 00, 01, ...: give the folder. The newest update is laid over the base game. Every read is checked against the NCA's hash trees, so a damaged
// dump fails. The output is written beside its place and moved there when it is complete.
//
// Of prod.keys only the keys that all consoles share are read; the console's own are skipped unparsed. Title keys come from the packages' common
// tickets. No key is printed or written: never format a LibHac key, its ToString is the key.
// (After nxnative's nx_extract by seedds, MIT; the containers are read by LibHac 0.19.0 by Alex Barney, MIT.)
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using LibHac.Common;
using LibHac.Common.Keys;
using LibHac.Fs;
using LibHac.Fs.Fsa;
using LibHac.FsSystem;
using LibHac.Ncm;
using LibHac.Spl;
using LibHac.Tools.Fs;
using LibHac.Tools.FsSystem;
using LibHac.Tools.FsSystem.NcaUtils;
using LibHac.Tools.FsSystem.RomFs;
using LibHac.Tools.Ncm;
using ContentType = LibHac.Ncm.ContentType;
using Path = System.IO.Path;

sealed class Fail(string message) : Exception(message);

static class Program {
    const IntegrityCheckLevel Check = IntegrityCheckLevel.ErrorOnInvalid;

    static int Main(string[] args) {
        if (args.Length < 3) {
            Console.Error.WriteLine("usage: game_extract <prod.keys> <output folder> <package>...");
            return 2;
        }
        string output = Path.GetFullPath(args[1].TrimEnd('/')), part = output + ".part";
        try {
            if (Path.Exists(output) || Path.Exists(part)) throw new Fail($"{output} or {part} exists already: move it away");
            Extract(args[0], args[2..], part);
            Directory.Move(part, output);
            Console.WriteLine($"done: {output}");
            return 0;
        } catch (Exception e) {
            Console.Error.WriteLine(e is Fail ? e.Message : $"{e.GetType().Name}: {e.Message}");
            return 1;
        }
    }

    static void Extract(string prodKeys, string[] packages, string part) {
        KeySet keys = CommonKeys(prodKeys);
        var contents = new Dictionary<string, Nca>();
        foreach (string package in packages) Open(keys, package, contents);
        List<Cnmt> titles = contents.Values.Where(nca => nca.Header.ContentType == NcaContentType.Meta).Select(Meta).ToList();
        List<Cnmt> games = titles.Where(title => title.Type == ContentMetaType.Application).ToList();
        if (games.Count != 1) throw new Fail($"the packages hold {games.Count} base games, not one");
        Cnmt? update = titles.Where(title => title.Type == ContentMetaType.Patch && title.ApplicationTitleId == games[0].TitleId)
                             .MaxBy(title => title.TitleVersion.Version);
        Nca game = ProgramOf(keys, games[0], contents);
        Nca? patch = update == null ? null : ProgramOf(keys, update, contents);
        Console.WriteLine($"base game {games[0].TitleId:X16}, " + (update == null ? "no update" : $"update v{update.TitleVersion.Version}"));

        IFileSystem exefs = patch == null ? game.OpenFileSystem(NcaSectionType.Code, Check) : game.OpenFileSystemWithPatch(patch, NcaSectionType.Code, Check);
        Copy(exefs, Path.Combine(part, "ExeFS"));
        PrintBuildIds(Path.Combine(part, "ExeFS"));
        IStorage romfs = patch == null ? game.OpenStorage(NcaSectionType.Data, Check) : game.OpenStorageWithPatch(patch, NcaSectionType.Data, Check);
        Copy(new RomFsFileSystem(romfs), Path.Combine(part, "RomFS"));
    }

    static KeySet CommonKeys(string path) {
        List<KeyInfo> common = KeySet.CreateKeyInfoList().Where(key => (key.Type & KeyInfo.KeyType.Device) == 0).ToList();
        bool IsCommon(string line) {
            int end = line.IndexOfAny(['=', ',']);
            return end > 0 && common.Any(key => key.Matches(line[..end].Trim().ToLowerInvariant(), out _, out bool ofDevice) && !ofDevice);
        }
        var keys = new KeySet();
        using var kept = new MemoryStream(Encoding.UTF8.GetBytes(string.Join('\n', File.ReadLines(path).Where(IsCommon))));
        ExternalKeyReader.ReadMainKeys(keys, kept, common, null);
        keys.DeriveKeys(null);
        if (keys.HeaderKey.IsZeros()) throw new Fail($"{path} holds no header_key");
        return keys;
    }

    // Adds a package's NCAs by content ID, and its title keys to the key set
    static void Open(KeySet keys, string path, Dictionary<string, Nca> contents) {
        IStorage storage = Directory.Exists(path) ? Joined(path) : new LocalStorage(path, FileAccess.Read);
        IFileSystem files = Container(keys, path, storage);
        foreach (DirectoryEntryEx entry in files.EnumerateEntries("*", SearchOptions.Default)) {
            string kind = Path.GetExtension(entry.Name).ToLowerInvariant();
            if (kind is not (".tik" or ".nca")) continue;
            using var file = new UniqueRef<IFile>();
            files.OpenFile(ref file.Ref, entry.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
            IStorage content = file.Release().AsStorage();
            if (kind == ".tik") AddTicket(keys, entry.Name, content);
            else contents[entry.Name[..entry.Name.IndexOf('.')].ToLowerInvariant()] = new Nca(keys, content);
        }
    }

    static IFileSystem Container(KeySet keys, string path, IStorage storage) {
        byte[] head = new byte[0x104];
        storage.Read(0, head).ThrowIfFailure();
        if (head.AsSpan(0, 4).SequenceEqual("PFS0"u8)) {
            var package = new PartitionFileSystem();
            package.Initialize(storage).ThrowIfFailure();
            return package;
        }
        if (head.AsSpan(0x100, 4).SequenceEqual("HEAD"u8)) return new Xci(keys, storage).OpenPartition(XciPartitionType.Secure);
        throw new Fail($"{path} is neither an NSP nor an XCI (an XCI must be dumped without its key area in front)");
    }

    static ConcatenationStorage Joined(string folder) {
        var parts = new List<IStorage>();
        while (File.Exists(Path.Combine(folder, $"{parts.Count:D2}"))) parts.Add(new LocalStorage(Path.Combine(folder, $"{parts.Count:D2}"), FileAccess.Read));
        int files = Directory.GetFiles(folder).Count(file => !Path.GetFileName(file).StartsWith('.'));
        if (parts.Count == 0 || files != parts.Count) throw new Fail($"{folder} is not a file in parts 00, 01, ...");
        return new ConcatenationStorage(parts, false);
    }

    // Signature type 0x10004 (RSA-2048, SHA-256): the encrypted title key at 0x180, its type at 0x281 (0 common), the rights ID at 0x2A0
    static void AddTicket(KeySet keys, string name, IStorage content) {
        byte[] ticket = new byte[0x2C0];
        content.Read(0, ticket).ThrowIfFailure();
        if (BitConverter.ToUInt32(ticket) != 0x10004) throw new Fail($"{name}: a ticket of a signature type not seen before");
        if (ticket[0x281] != 0) throw new Fail($"{name} is tied to a console: dump again with nxdumptool's \"tik: remove console specific data\" on");
        keys.ExternalKeySet.Add(new RightsId(ticket.AsSpan(0x2A0, 16)), new AccessKey(ticket.AsSpan(0x180, 16))).ThrowIfFailure();
    }

    static Cnmt Meta(Nca nca) {
        IFileSystem files = nca.OpenFileSystem(0, Check);
        using var file = new UniqueRef<IFile>();
        files.OpenFile(ref file.Ref, files.EnumerateEntries("*.cnmt", SearchOptions.Default).First().FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
        return new Cnmt(file.Release().AsStream());
    }

    static Nca ProgramOf(KeySet keys, Cnmt title, Dictionary<string, Nca> contents) {
        CnmtContentEntry program = title.ContentEntries.First(entry => entry.Type == ContentType.Program);
        string id = Convert.ToHexString(program.NcaId).ToLowerInvariant();
        if (!contents.TryGetValue(id, out Nca? nca)) throw new Fail($"{title.TitleId:X16}: its program {id} is not in the packages");
        if (nca.Header.HasRightsId && !keys.ExternalKeySet.Contains(new RightsId(nca.Header.RightsId)))
            throw new Fail($"{title.TitleId:X16}: its ticket is not in the packages");
        return nca;
    }

    static void Copy(IFileSystem files, string folder) {
        byte[] buffer = new byte[8 << 20];
        long bytes = 0;
        int count = 0;
        Directory.CreateDirectory(folder);
        foreach (DirectoryEntryEx entry in files.EnumerateEntries("*", SearchOptions.RecurseSubdirectories)) {
            string target = Path.Combine(folder, entry.FullPath.TrimStart('/'));
            if (entry.Type == DirectoryEntryType.Directory) {
                Directory.CreateDirectory(target);
                continue;
            }
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            using var file = new UniqueRef<IFile>();
            files.OpenFile(ref file.Ref, entry.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
            using FileStream copy = File.Create(target);
            while (copy.Position < entry.Size) {
                file.Get.Read(out long got, copy.Position, buffer, ReadOption.None).ThrowIfFailure();
                if (got <= 0) throw new Fail($"{entry.FullPath}: no data at {copy.Position}");
                copy.Write(buffer, 0, (int)got);
            }
            count++;
            bytes += entry.Size;
        }
        Console.WriteLine($"{Path.GetFileName(folder)}: {count} files, {bytes} bytes");
    }

    // As game.json's main_build_id names the version
    static void PrintBuildIds(string exefs) {
        foreach (string path in Directory.GetFiles(exefs).Order()) {
            byte[] head = new byte[0x50];
            using FileStream file = File.OpenRead(path);
            if (file.ReadAtLeast(head, head.Length, false) == head.Length && head.AsSpan(0, 4).SequenceEqual("NSO0"u8))
                Console.WriteLine($"  {Path.GetFileName(path)}: build {Convert.ToHexString(head, 0x40, 16).ToLowerInvariant()}");
        }
    }
}
