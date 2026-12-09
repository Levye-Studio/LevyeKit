import java.io.*;
import java.nio.file.*;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.*;
import java.util.zip.*;

/** Archive operations used after the Android JDK has been resolved. */
class AndroidArchive {
    private static Path workingDirectory = Path.of("").toAbsolutePath();

    private static Path inputPath(String path) {
        return workingDirectory.resolve(path).normalize();
    }

    private static void checkName(String name) throws IOException {
        if (name.isEmpty() || name.startsWith("/") || name.contains("\\") || name.contains(":"))
            throw new IOException("Unsafe ZIP entry: " + name);
        for (String part : name.split("/"))
            if (part.equals("..") || part.equals("."))
                throw new IOException("Unsafe ZIP entry: " + name);
    }

    // ZipFile does not verify CRCs when reading streams. Check both CRC and size explicitly.
    private static void copyChecked(ZipFile zip, ZipEntry entry, OutputStream output) throws IOException {
        CRC32 crc = new CRC32();
        long size = 0;
        byte[] buffer = new byte[65536];
        try (InputStream input = zip.getInputStream(entry)) {
            int count;
            while ((count = input.read(buffer)) != -1) {
                crc.update(buffer, 0, count);
                output.write(buffer, 0, count);
                size += count;
            }
        }
        if (size != entry.getSize() || crc.getValue() != entry.getCrc())
            throw new IOException("ZIP CRC/size mismatch: " + entry.getName());
    }

    private static List<ZipEntry> entries(ZipFile zip) throws IOException {
        return entries(zip, false);
    }

    private static String aapt2Name(String name) throws IOException {
        if (name.startsWith("assets/") && File.separatorChar == '\\')
            name = name.replace('\\', '/');
        checkName(name);
        return name;
    }

    private static List<ZipEntry> entries(ZipFile zip, boolean aapt2) throws IOException {
        List<ZipEntry> entries = new ArrayList<>();
        Set<String> names = new HashSet<>();
        var iterator = zip.entries();
        while (iterator.hasMoreElements()) {
            ZipEntry entry = iterator.nextElement();
            String name = aapt2 ? aapt2Name(entry.getName()) : entry.getName();
            checkName(name);
            if (!names.add(name))
                throw new IOException("Duplicate ZIP entry: " + entry.getName());
            entries.add(entry);
        }
        return entries;
    }

    private static void validate(Path archive) throws IOException {
        try (ZipFile zip = new ZipFile(archive.toFile())) {
            for (ZipEntry entry : entries(zip))
                copyChecked(zip, entry, OutputStream.nullOutputStream());
        }
    }

    private static void extract(Path archive, Path destination, boolean aapt2) throws IOException {
        // Validate the entire archive before writing. Never follow existing symlinks.
        try (ZipFile zip = new ZipFile(archive.toFile())) {
            for (ZipEntry entry : entries(zip, aapt2))
                copyChecked(zip, entry, OutputStream.nullOutputStream());
        }
        Path root = destination.toAbsolutePath().normalize();
        try (ZipFile zip = new ZipFile(archive.toFile())) {
            for (ZipEntry entry : entries(zip, aapt2)) {
                String name = aapt2 ? aapt2Name(entry.getName()) : entry.getName();
                Path target = root.resolve(name).normalize();
                if (!target.startsWith(root)) throw new IOException("ZIP entry escapes destination");
                for (Path parent = target; parent != null; parent = parent.getParent()) {
                    if (Files.exists(parent, LinkOption.NOFOLLOW_LINKS)) {
                        var attributes = Files.readAttributes(parent, BasicFileAttributes.class,
                                                              LinkOption.NOFOLLOW_LINKS);
                        // Windows directory junctions are reparse points, not Java symlinks.
                        if (attributes.isSymbolicLink() || attributes.isOther())
                            throw new IOException("Link or special file in extraction path");
                    }
                }
                if (entry.isDirectory()) {
                    Files.createDirectories(target);
                } else {
                    Files.createDirectories(target.getParent());
                    try (OutputStream output = Files.newOutputStream(target, StandardOpenOption.CREATE_NEW)) {
                        copyChecked(zip, entry, output);
                    }
                }
            }
        }
    }

    private static void addFile(ZipOutputStream zip, Path file, String name, boolean stored) throws IOException {
        checkName(name);
        if (Files.isSymbolicLink(file) || !Files.isRegularFile(file))
            throw new IOException("Not a regular archive input: " + file);
        ZipEntry entry = new ZipEntry(name);
        entry.setLastModifiedTime(Files.getLastModifiedTime(file));
        if (stored) {
            CRC32 crc = new CRC32();
            long size;
            try (InputStream input = new CheckedInputStream(Files.newInputStream(file), crc)) {
                size = input.transferTo(OutputStream.nullOutputStream());
            }
            entry.setMethod(ZipEntry.STORED);
            entry.setSize(size);
            entry.setCompressedSize(size);
            entry.setCrc(crc.getValue());
        }
        zip.putNextEntry(entry);
        Files.copy(file, zip);
        zip.closeEntry();
    }

    private static void store(Path archive, List<String> names) throws IOException {
        Set<String> replacements = new LinkedHashSet<>(names);
        if (replacements.size() != names.size()) throw new IOException("Duplicate replacement entry");
        for (String name : names) checkName(name);
        Path temporary = Files.createTempFile(archive.toAbsolutePath().getParent(), ".apk-", ".zip");
        try {
            try (ZipFile source = new ZipFile(archive.toFile());
                 ZipOutputStream output = new ZipOutputStream(Files.newOutputStream(temporary))) {
                if (source.getComment() != null) output.setComment(source.getComment());
                for (ZipEntry entry : entries(source, true)) {
                    String name = aapt2Name(entry.getName());
                    if (replacements.contains(name)) {
                        copyChecked(source, entry, OutputStream.nullOutputStream());
                        continue;
                    }
                    // Preserve names, methods, timestamps, comments and extra fields.
                    // Deflated bytes may differ; native libraries are always STORED.
                    ZipEntry copy = new ZipEntry(entry);
                    if (!name.equals(entry.getName())) {
                        copy = new ZipEntry(name);
                        copy.setMethod(entry.getMethod());
                        copy.setSize(entry.getSize());
                        copy.setCrc(entry.getCrc());
                        if (entry.getMethod() == ZipEntry.STORED)
                            copy.setCompressedSize(entry.getSize());
                        if (entry.getExtra() != null) copy.setExtra(entry.getExtra());
                        if (entry.getComment() != null) copy.setComment(entry.getComment());
                        if (entry.getLastModifiedTime() != null) copy.setLastModifiedTime(entry.getLastModifiedTime());
                        if (entry.getLastAccessTime() != null) copy.setLastAccessTime(entry.getLastAccessTime());
                        if (entry.getCreationTime() != null) copy.setCreationTime(entry.getCreationTime());
                    }
                    if (copy.getMethod() == ZipEntry.DEFLATED) copy.setCompressedSize(-1);
                    output.putNextEntry(copy);
                    copyChecked(source, entry, output);
                    output.closeEntry();
                }
                for (String name : names) addFile(output, inputPath(name), name, true);
            }
            validate(temporary);
            try {
                Files.move(temporary, archive, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            } catch (AtomicMoveNotSupportedException exception) {
                Files.move(temporary, archive, StandardCopyOption.REPLACE_EXISTING);
            }
        } finally {
            Files.deleteIfExists(temporary);
        }
    }

    private static void pack(Path archive, Path directory) throws IOException {
        Path root = directory.toAbsolutePath().normalize();
        if (archive.toAbsolutePath().normalize().startsWith(root))
            throw new IOException("Archive output must be outside module input");
        try (var paths = Files.walk(root);
             ZipOutputStream output = new ZipOutputStream(Files.newOutputStream(archive))) {
            for (Path file : paths.sorted().toList()) {
                if (Files.isSymbolicLink(file)) throw new IOException("Symlink in module input");
                if (Files.isDirectory(file)) continue;
                String name = root.relativize(file).toString().replace(File.separatorChar, '/');
                addFile(output, file, name, name.startsWith("lib/") && name.endsWith(".so"));
            }
        }
        validate(archive);
    }

    /** Runs validate, extract, store (relative entry paths), or pack (module contents only). */
    public static void main(String[] args) throws Exception {
        if (args.length == 1 && args[0].equals("--environment")) {
            workingDirectory = Path.of(System.getenv("LEVYE_ARCHIVE_CWD"));
            args = new String[Integer.parseInt(System.getenv("LEVYE_ARCHIVE_ARG_COUNT"))];
            for (int index = 0; index < args.length; ++index)
                args[index] = Objects.requireNonNull(System.getenv("LEVYE_ARCHIVE_ARG_" + index));
        }
        if (args.length < 2) throw new IllegalArgumentException("Missing archive operation/path");
        Path archive = inputPath(args[1]);
        switch (args[0]) {
            case "validate" -> validate(archive);
            case "extract" -> extract(archive, inputPath(args[2]), false);
            case "extract-aapt2" -> extract(archive, inputPath(args[2]), true);
            case "store" -> store(archive, Arrays.asList(args).subList(2, args.length));
            case "pack" -> pack(archive, inputPath(args[2]));
            default -> throw new IllegalArgumentException("Unknown archive operation: " + args[0]);
        }
    }
}
