#!/usr/bin/env python3
"""Install imtools and register im with the desktop file manager."""

import argparse
import errno
import os
from pathlib import Path
import plistlib
import shlex
import shutil
import subprocess
import sys
import tempfile
from xml.parsers.expat import ExpatError


DESKTOP = Path(__file__).resolve().parent
ENTRY = "applications/org.imtools.im.desktop"
ICON_THEME = "icons/hicolor"
TOOLS = ("im", "pst", "pstray")
ALIASES = {
    "jpg": "jpeg jfif jpe", "tiff": "tif", "ppm": "pnm", "heic": "heif", "hdr": "rgbe",
    "j2k": "j2c jpc", "raw": "dng cr2 cr3 crw nef nrw arw raf orf rw2 pef",
}
MIME = {
    "png": "image/png", "gif": "image/gif", "bmp": "image/bmp", "qoi": "image/qoi",
    "ppm": "image/x-portable-pixmap;image/x-portable-anymap", "pgm": "image/x-portable-graymap",
    "pbm": "image/x-portable-bitmap", "pam": "image/x-portable-arbitrarymap", "tga": "image/x-tga",
    "ico": "image/vnd.microsoft.icon", "icns": "image/x-icns", "psd": "image/vnd.adobe.photoshop",
    "hdr": "image/vnd.radiance",
    "jpg": "image/jpeg", "webp": "image/webp", "avif": "image/avif", "jxl": "image/jxl",
    "heic": "image/heif;image/heic", "tiff": "image/tiff", "svg": "image/svg+xml",
    "exr": "image/x-exr", "jp2": "image/jp2", "j2k": "image/x-jp2-codestream", "pdf": "application/pdf",
    "raw": ("image/x-adobe-dng;image/x-canon-cr2;image/x-canon-cr3;image/x-canon-crw;image/x-fuji-raf;"
            "image/x-nikon-nef;image/x-nikon-nrw;image/x-olympus-orf;image/x-panasonic-rw2;"
            "image/x-pentax-pef;image/x-sony-arw"),
}


def checked_path(path):
    path = Path.cwd() / path
    if ".." in path.parts:
        raise ValueError(f"unexpected '..' in {path}")
    current = Path(path.anchor)
    for part in path.parts[1:]:
        current /= part
        if current.is_symlink():
            if sys.platform == "darwin" and current.as_posix() in ("/tmp", "/var", "/etc"):
                if os.readlink(current) in (f"private/{part}", f"/private/{part}"):
                    current = Path("/private") / part
                    continue
            raise ValueError(f"unexpected symlink in {current}")
    return current


def staged(destdir, path):
    if not path.is_absolute() or (destdir and not Path(destdir).is_absolute()):
        raise ValueError("installation directories must be absolute")
    return checked_path(Path(destdir) / path.relative_to(path.anchor) if destdir else path)


def readable_formats(viewer):
    return set(subprocess.check_output([viewer, "formats", "--read"], env=dict(os.environ, IM_SKIP=""),
                                       text=True, timeout=15).split())


def readable_extensions(formats):
    return sorted({ext for fmt in formats for ext in [fmt, *ALIASES.get(fmt, "").split()]})


def desktop_arg(path):
    if not path.is_absolute() or ".." in path.parts or any(c in str(path) for c in "\t\r\n"):
        raise ValueError("desktop executable paths must be absolute without '..', tabs or newlines")
    exe = "".join("\\" + c if c in '\\"$`' else c for c in str(path))
    return exe.replace("\\", "\\\\").replace("%", "%%")


def desktop_entry(bindir, datadir, formats):
    template = (DESKTOP / "im.desktop.in").read_text(encoding="utf-8")
    mime = "".join(types + ";" for fmt, types in MIME.items() if fmt in formats)
    return template.replace("@MIME@", mime).replace(
        '"@OPEN@" "@IM@"', f'"{desktop_arg(datadir / "imtools/open-image")}" "{desktop_arg(bindir / "im")}"'
    )


def target_path(path):
    path = checked_path(path)
    if path.exists() and not path.is_file():
        raise ValueError(f"expected a regular file: {path}")
    return path


def install(command, root, files):
    entries = [
        (checked_path(source), target_path(root / name), mode)
        for name, (source, mode) in files.items()
    ]
    for source, _, _ in entries:
        if not source.is_file():
            raise ValueError(f"missing source file: {source}")
    for source, target, mode in entries:
        if command and command != "install":
            command_args = shlex.split(command)
            subprocess.run([*command_args, "-d", target.parent], check=True)
            subprocess.run([*command_args, "-m", mode, source, target], check=True)
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(dir=target.parent, delete=False) as f:
            tmp = Path(f.name)
        try:
            shutil.copyfile(source, tmp)
            tmp.chmod(int(mode, 8))
            os.replace(tmp, target)
        finally:
            tmp.unlink(missing_ok=True)


def uninstall(root, files):
    targets = [target_path(root / name) for name in files]
    for path in targets:
        try:
            path.unlink()
        except FileNotFoundError:
            continue
        for parent in path.parents:
            if parent == root:
                break
            try:
                parent.rmdir()
            except FileNotFoundError:
                continue
            except OSError as error:
                if error.errno not in (errno.ENOTEMPTY, errno.EEXIST):
                    raise
                break


def macos_document_plist(viewer):
    formats = readable_formats(viewer)
    extensions = set(readable_extensions(formats))
    native = {
        "png": "public.png", "jpg": "public.jpeg", "gif": "com.compuserve.gif",
        "bmp": "com.microsoft.bmp", "tiff": "public.tiff", "webp": "org.webmproject.webp",
        "avif": "public.avif", "heic": "public.heic public.heif", "jxl": "public.jpeg-xl",
        "ppm": "public.pbm", "pgm": "public.pbm", "pbm": "public.pbm", "tga": "com.truevision.tga-image",
        "ico": "com.microsoft.ico", "icns": "com.apple.icns", "psd": "com.adobe.photoshop-image",
        "hdr": "public.radiance", "exr": "com.ilm.openexr-image", "svg": "public.svg-image",
        "jp2": "public.jpeg-2000", "j2k": "public.jpeg-2000", "pdf": "com.adobe.pdf",
        "raw": ("com.adobe.raw-image com.canon.cr2-raw-image com.canon.cr3-raw-image com.canon.crw-raw-image "
                "com.nikon.raw-image com.nikon.nrw-raw-image com.sony.arw-raw-image com.fuji.raw-image "
                "com.olympus.raw-image com.olympus.sr-raw-image com.olympus.or-raw-image "
                "com.panasonic.rw2-raw-image com.panasonic.raw-image com.leica.raw-image com.pentax.raw-image"),
    }
    types = {uti for fmt in formats for uti in native.get(fmt, "").split()}
    imported = []
    for ext, description, parent, mime in (
        ("qoi", "Quite OK Image", "public.image", "image/qoi"),
        ("pam", "Portable Arbitrary Map", "public.image", "image/x-portable-arbitrarymap"),
        ("pnm", "Portable Anymap", "public.pbm", "image/x-portable-anymap"),
        ("jfif", "JPEG File Interchange Format", "public.jpeg", None),
        ("jpc", "JPEG 2000 Codestream", "public.jpeg-2000", None),
        ("rgbe", "Radiance RGBE Image", "public.radiance", None),
    ):
        if ext in extensions:
            uti = "org.imtools." + ext
            types.add(uti)
            tags = {"public.filename-extension": [ext]}
            if mime:
                tags["public.mime-type"] = mime
            imported.append({"UTTypeIdentifier": uti, "UTTypeDescription": description,
                             "UTTypeConformsTo": [parent], "UTTypeTagSpecification": tags})
    with (DESKTOP / "Info.plist").open("rb") as source:
        plist = plistlib.load(source)
    plist["CFBundleDocumentTypes"][0]["LSItemContentTypes"] = sorted(types)
    if imported:
        plist["UTImportedTypeDeclarations"] = imported
    return plistlib.dumps(plist, sort_keys=False)


def check_macos_bundle(root, name, files):
    plist = target_path(root / f"{name}.app/Contents/Info.plist")
    if plist.exists():
        with plist.open("rb") as stream:
            metadata = plistlib.load(stream)
        if not isinstance(metadata, dict) or metadata.get("CFBundleIdentifier") != f"org.imtools.{name}":
            raise ValueError(f"another application owns {plist}")
    elif any(target_path(root / member).exists() for member in files):
        raise ValueError(f"cannot identify existing application without {plist}")


def app(args):
    root = args.build_dir if args.action == "app" else staged(args.destdir, args.appdir)
    files = {
        "im.app/Contents/Info.plist": (DESKTOP / "Info.plist", "644"),
        "im.app/Contents/MacOS/im-launcher": (args.build_dir / "im-launcher", "755"),
        "im.app/Contents/MacOS/im": (DESKTOP.parent / "im/im", "755"),
        "im.app/Contents/MacOS/pst": (DESKTOP.parent / "pst/pst", "755"),
        "im.app/Contents/Resources/im.icns": (DESKTOP / "icons/im.icns", "644"),
    }
    check_macos_bundle(root, "im", files)
    signature = "im.app/Contents/_CodeSignature/CodeResources"
    if args.action == "uninstall-app" or (args.action == "install-app" and
                                           (sys.platform == "darwin" or (args.build_dir / signature).is_file())):
        files[signature] = (args.build_dir / signature, "644")
    if args.action == "uninstall-app":
        return uninstall(root, reversed(files))
    if args.action == "app" and (sys.platform == "darwin" or not (DESKTOP.parent / "pst/pst").is_file()):
        subprocess.run(["make", "-C", DESKTOP.parent.parent, "pst"], check=True)
    if args.action == "install-app":
        files = {name: (args.build_dir / name, mode) for name, (_, mode) in files.items()}
        return install(args.install, root, files)
    with tempfile.TemporaryDirectory() as temp:
        generated = Path(temp) / "Info.plist"
        generated.write_bytes(macos_document_plist(DESKTOP.parent / "im/im"))
        files["im.app/Contents/Info.plist"] = (generated, "644")
        install(args.install, root, files)
    if sys.platform == "darwin":
        target_path(root / signature)
        subprocess.run(["codesign", "--force", "--sign", "-", root / "im.app"], check=True)


def macos_tool_icon(name, work):
    icons = work / f"{name}.iconset"
    icons.mkdir()
    source = work / f"{name}.svg"
    svg = (DESKTOP / f"icons/{name}.svg").read_text(encoding="utf-8")
    source.write_text(svg.replace('width="64" height="64"', 'width="1024" height="1024"', 1), encoding="utf-8")
    largest = icons / "icon_512x512@2x.png"
    subprocess.run(["/usr/bin/sips", "-s", "format", "png", source, "--out", largest],
                   check=True, stdout=subprocess.DEVNULL)
    for size in (16, 32, 128, 256, 512):
        for scale, suffix in ((1, ""), (2, "@2x")):
            png = icons / f"icon_{size}x{size}{suffix}.png"
            if png != largest:
                subprocess.run(["/usr/bin/sips", "-Z", str(size * scale), largest, "--out", png],
                               check=True, stdout=subprocess.DEVNULL)
    icon = work / f"{name}.icns"
    subprocess.run(["/usr/bin/iconutil", "-c", "icns", "-o", icon, icons], check=True)
    return icon


def macos_tools(args, root, removing=False):
    for name, description in (("pst", "Select a window or region to edit in im."),
                              ("pstray", "Capture screenshots and recordings from the menu bar.")):
        bundle = f"{name}.app"
        contents = f"{bundle}/Contents"
        plist = f"{contents}/Info.plist"
        exe = f"{contents}/MacOS/{name}"
        icon = f"{contents}/Resources/{name}.icns"
        signature = f"{contents}/_CodeSignature/CodeResources"
        modes = {plist: "644", exe: "755", icon: "644", signature: "644"}
        check_macos_bundle(root, name, modes)
        if removing:
            uninstall(root, reversed(modes))
            continue
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            info = work / "Info.plist"
            info.write_bytes(plistlib.dumps({
                "CFBundleIdentifier": f"org.imtools.{name}", "CFBundleExecutable": name,
                "CFBundleName": name, "CFBundleDisplayName": name, "CFBundlePackageType": "APPL",
                "CFBundleIconFile": f"{name}.icns", "CFBundleShortVersionString": "1.0", "CFBundleVersion": "1",
                "CFBundleGetInfoString": description, "LSApplicationCategoryType": "public.app-category.utilities",
                "LSUIElement": True, "NSHighResolutionCapable": True,
            }))
            install(None, work, {plist: (info, modes[plist]), exe: (DESKTOP.parent / name / name, modes[exe]),
                                 icon: (macos_tool_icon(name, work), modes[icon])})
            subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", work / bundle], check=True)
            install(args.install, root, {path: (work / path, mode) for path, mode in modes.items()})


def desktop(args):
    removing = args.action.startswith("uninstall")
    root = staged(args.destdir, args.datadir)
    files = {
        f"{ICON_THEME}/scalable/apps/org.imtools.{name}.svg": (DESKTOP / "icons" / f"{name}.svg", "644")
        for name in ("im", "pst", "pstray")
    }
    files[f"{ICON_THEME}/scalable/status/org.imtools.pstray-symbolic.svg"] = (
        DESKTOP / "icons/pstray-template.svg", "644"
    )
    files["imtools/open-image"] = (DESKTOP / "open-image", "755")
    tools = {f"applications/org.imtools.{name}.desktop": (name, label, extra)
             for name, label, extra in (("pst", "Screen Capture", " @ im"), ("pstray", "Screenshot Tray", ""))}
    menus = {"menus/applications-merged/imtools.menu": (DESKTOP / "imtools.menu", "644")}
    config = Path(os.getenv("XDG_CONFIG_HOME") or Path.home() / ".config")
    config = staged(args.destdir, config)
    files["desktop-directories/imtools.directory"] = (DESKTOP / "imtools.directory", "644")
    if removing:
        uninstall(config, menus)
        uninstall(root, [ENTRY, *tools, *files])
    else:
        with tempfile.TemporaryDirectory() as temp:
            entry = Path(temp) / "im.desktop"
            viewer = DESKTOP.parent / "im/im"
            formats = readable_formats(viewer) if sys.platform.startswith("linux") and viewer.is_file() else {
                "png", "bmp", "ppm", "pgm", "pbm", "pam", "qoi", "tga", "gif", "ico", "icns", "psd", "hdr"}
            for path, (name, label, extra) in tools.items():
                tool = Path(temp) / (name + ".desktop")
                tool.write_text(f"[Desktop Entry]\nType=Application\nName={name}\nGenericName={label}\n"
                                f'Exec="{desktop_arg(args.bindir / name)}"{extra}\nIcon=org.imtools.{name}\n'
                                "Terminal=false\nCategories=Graphics;X-imtools;\n", encoding="utf-8")
                files[path] = (tool, "644")
            entry.write_text(desktop_entry(args.bindir, args.datadir, formats), encoding="utf-8")
            files[ENTRY] = (entry, "644")
            install(args.install, root, files)
            install(args.install, config, menus)
    applications = root / "applications"
    if sys.platform.startswith("linux") and not args.destdir and applications.is_dir():
        refresh = shutil.which("update-desktop-database")
        if refresh:
            subprocess.run([refresh, applications], check=True)
    try:
        os.utime(root / ICON_THEME, follow_symlinks=False)
    except (FileNotFoundError, PermissionError):
        pass


def windows_viewer_associations(viewer, extensions):
    import ctypes
    import winreg

    user = winreg.HKEY_CURRENT_USER
    name = "im Image Viewer"
    progid = "imtools.im.Image"
    classes = r"Software\Classes"
    program = classes + "\\" + progid
    capabilities = r"Software\imtools\im\Capabilities"
    associations = capabilities + r"\FileAssociations"
    applications = r"Software\RegisteredApplications"
    command_key = program + r"\shell\open\command"
    command = f'"{viewer}" v --siblings -- "%1"'
    icon = f'"{viewer}",0'

    def put(path, key, value):
        with winreg.CreateKey(user, path) as handle:
            kind = winreg.REG_NONE if value is None else winreg.REG_SZ
            winreg.SetValueEx(handle, key, 0, kind, value)

    def get(path, key):
        try:
            with winreg.OpenKey(user, path) as handle:
                return winreg.QueryValueEx(handle, key)[0]
        except FileNotFoundError:
            return None

    def remove(path, key):
        try:
            with winreg.OpenKey(user, path, 0, winreg.KEY_SET_VALUE) as handle:
                winreg.DeleteValue(handle, key)
        except FileNotFoundError:
            pass

    previous_command = get(command_key, "") or ""
    tail = '" v --siblings -- "%1"'
    previous_viewer = Path(previous_command[1:-len(tail)]) if previous_command.startswith('"') and previous_command.endswith(tail) else None
    desired = {"." + ext.lstrip(".").lower() for ext in extensions or ()}
    if extensions is not None and not desired:
        raise ValueError("the installed viewer reports no readable formats")
    if any(not ext[1:].isascii() or not ext[1:].isalnum() for ext in desired):
        raise ValueError("invalid image extension")

    windows_shortcuts(viewer, extensions is not None, previous_viewer)
    if extensions is None and previous_viewer != viewer:
        return
    previous = set()
    try:
        with winreg.OpenKey(user, associations) as handle:
            for i in range(winreg.QueryInfoKey(handle)[1]):
                ext, value, _ = winreg.EnumValue(handle, i)
                if ext.startswith(".") and ext[1:].isascii() and ext[1:].isalnum() and value == progid:
                    previous.add(ext)
    except FileNotFoundError:
        pass
    for ext in previous - desired:
        remove(classes + "\\" + ext + r"\OpenWithProgids", progid)
        remove(associations, ext)

    if extensions is not None:
        put(command_key, "", command)
        put(program, "", "Image")
        put(program, "AllowSilentDefaultTakeOver", "")
        put(program + r"\DefaultIcon", "", icon)
        put(program + r"\Application", "ApplicationName", name)
        put(program + r"\Application", "ApplicationIcon", icon)
        put(capabilities, "ApplicationName", name)
        put(capabilities, "ApplicationDescription", "View and edit images with im.")
        put(capabilities, "ApplicationIcon", icon)
        for ext in sorted(desired):
            put(associations, ext, progid)
            put(classes + "\\" + ext + r"\OpenWithProgids", progid, None)
        put(applications, name, capabilities)
    else:
        if get(applications, name) == capabilities:
            remove(applications, name)
        for path in (associations, capabilities, command_key, program + r"\shell\open", program + r"\shell",
                     program + r"\Application", program + r"\DefaultIcon", program):
            try:
                winreg.DeleteKey(user, path)
            except FileNotFoundError:
                pass
    ctypes.windll.shell32.SHChangeNotify(0x08000000, 0, None, None)


def windows_shortcuts(viewer, installing, previous_viewer):
    powershell = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
    env = dict(os.environ, IMTOOLS_SHORTCUT_BIN=str(viewer.parent),
               IMTOOLS_SHORTCUT_OLD=str(previous_viewer.parent) if installing and previous_viewer else "",
               IMTOOLS_SHORTCUT_INSTALL="1" if installing else "0")
    script = r"""
$ErrorActionPreference = 'Stop'
$shell = New-Object -ComObject WScript.Shell
$folder = Join-Path ($shell.SpecialFolders.Item('Programs')) 'imtools'
$install = $env:IMTOOLS_SHORTCUT_INSTALL -eq '1'
if ($install) { [IO.Directory]::CreateDirectory($folder) | Out-Null }
foreach ($entry in @(@('im', 'v --open'), @('pst', '@ im'), @('pstray', ''))) {
    $name, $arguments = $entry
    $path = Join-Path $folder "$name.lnk"
    $target = Join-Path $env:IMTOOLS_SHORTCUT_BIN "$name.exe"
    $exists = [IO.File]::Exists($path)
    if (!$install -and !$exists) { continue }
    $link = $shell.CreateShortcut($path)
    if ($exists -and $link.TargetPath -ne $target) {
        if (!$install) { continue }
        if (!$env:IMTOOLS_SHORTCUT_OLD -or $link.TargetPath -ne (Join-Path $env:IMTOOLS_SHORTCUT_OLD "$name.exe")) {
            throw "Another application owns $path"
        }
    }
    if ($install) {
        $link.TargetPath = $target
        $link.Arguments = $arguments
        $link.WorkingDirectory = [Environment]::GetFolderPath('MyPictures')
        $link.Save()
    } else { [IO.File]::Delete($path) }
}
if (!$install -and [IO.Directory]::Exists($folder) -and ![IO.Directory]::GetFileSystemEntries($folder).Length) {
    [IO.Directory]::Delete($folder)
}
"""
    subprocess.run([powershell, "-NoProfile", "-NonInteractive", "-Command", script], env=env, check=True)


def windows_register(viewer, extensions):
    windows_viewer_associations(viewer, extensions)


def windows_unregister(viewer):
    windows_viewer_associations(viewer, None)


def windows_choose_default():
    uri = "ms-settings:defaultapps"
    if sys.getwindowsversion().build >= 22000:
        uri += "?registeredAppUser=im%20Image%20Viewer"
    os.startfile(uri)


def macos_group(args):
    removing = args.action.startswith("uninstall")
    if args.action == "install-app" and sys.platform == "darwin":
        subprocess.run(["make", "-C", DESKTOP.parent.parent, "pstray", "app", "APP_BUILD_DIR=" + str(args.build_dir)], check=True)
    args.action = "uninstall-app" if removing else "install-app"
    args.appdir /= "imtools"
    root = staged(args.destdir, args.appdir)
    app(args)
    macos_tools(args, root, removing)
    if not args.destdir and not removing and sys.platform == "darwin":
        register = Path("/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister")
        if register.is_file():
            subprocess.run([register, "-f", root / "im.app"], check=True)


def linux_links(bindir, programs, removing):
    if not removing:
        bindir.mkdir(parents=True, exist_ok=True)
    for name in TOOLS:
        link = bindir / name
        target = os.path.relpath(programs / name, bindir)
        if link.is_symlink():
            if os.readlink(link) != target:
                if removing:
                    continue
                raise ValueError(f"another program owns {link}")
            if removing:
                link.unlink()
            continue
        if not removing:
            target_path(link)
            with tempfile.TemporaryDirectory(dir=bindir) as tmp:
                new = Path(tmp) / name
                new.symlink_to(target)
                os.replace(new, link)


def choose_default(args):
    if args.destdir:
        raise ValueError("choose defaults in a live installation")
    if sys.platform == "win32":
        windows_choose_default()
    elif sys.platform == "darwin":
        print("In Finder, select an image, choose File > Get Info > Open with > im, then Change All.")
    else:
        entry = args.datadir / ENTRY
        if not entry.is_file():
            raise ValueError("install imtools before choosing it as the default viewer")
        mime = next(line[9:].strip(";").split(";") for line in entry.read_text().splitlines()
                    if line.startswith("MimeType="))
        images = [t for t in mime if t.startswith("image/")]
        if shutil.which("xdg-mime"):
            subprocess.run(["xdg-mime", "default", entry.name, *images], check=True)
        else:
            for image in images:
                subprocess.run(["gio", "mime", image, entry.name], check=True)


def suite(args):
    win = sys.platform == "win32"
    suffix = ".exe" if win else ""
    bindir = staged(args.destdir, args.bindir)
    datadir = staged(args.destdir, args.datadir)
    viewer = bindir / ("im" + suffix)
    binaries = {name + suffix: (DESKTOP.parent / name / (name + suffix), "755") for name in TOOLS}
    data = {}
    for name in TOOLS:
        folder = DESKTOP.parent / name
        data["man/man1/" + name + ".1"] = (folder / (name + ".1"), "644")
        for ext, dest in (("bash", "bash-completion/completions/" + name), ("fish", "fish/vendor_completions.d/" + name + ".fish"),
                          ("ps1", "powershell/completions/" + name + ".ps1"), ("zsh", "zsh/site-functions/_" + name)):
            source = folder / "completions" / ("_" + name if ext == "zsh" else name + "." + ext)
            if source.is_file():
                data[dest] = (source, "644")

    removing = args.action == "uninstall"
    linux = sys.platform.startswith("linux")
    programs = bindir.parent / "libexec/imtools" if linux else bindir
    if removing:
        if win and not args.destdir:
            windows_unregister(viewer)
        if linux:
            linux_links(bindir, programs, True)
        uninstall(programs, binaries)
        uninstall(datadir, data)
    else:
        tree = DESKTOP.parent.parent
        if (tree / "Makefile").is_file() and shutil.which("make"):
            targets = ["imtools", "app", "APP_BUILD_DIR=" + str(args.build_dir)] if sys.platform == "darwin" else ["imtools"]
            subprocess.run(["make", "-C", tree, *targets], check=True)
        install(args.install, programs, binaries)
        if linux:
            linux_links(bindir, programs, False)
        install(args.install, datadir, data)
        if win and not args.destdir:
            windows_register(viewer, readable_extensions(readable_formats(viewer)))
    if sys.platform == "darwin":
        macos_group(args)
    elif not win:
        desktop(args)
    if not removing and not args.destdir and not os.getenv("IMTOOLS_CONFIG"):
        subprocess.run([viewer, "config", "init"], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("install", "uninstall", "default", "app", "install-app", "uninstall-app", "install-desktop", "uninstall-desktop"))
    parser.add_argument("-V", "--version", action="version", version="imtools package 1.0")
    parser.add_argument("--build-dir", type=Path, default=os.getenv("APP_BUILD_DIR", DESKTOP / "build"),
                        help="directory containing im-launcher and im.app")
    parser.add_argument("--destdir", default=os.getenv("DESTDIR", ""), help="staging root")
    parser.add_argument("--appdir", type=Path, default=os.getenv("APPDIR", Path.home() / "Applications"))
    parser.add_argument("--prefix", type=Path, help="base directory for binaries, manuals and completions")
    parser.add_argument("--bindir", type=Path, default=os.getenv("BINDIR"))
    parser.add_argument("--datadir", type=Path, default=os.getenv("DATADIR"))
    parser.add_argument("--install", default=os.getenv("INSTALL"), help="install command")
    args = parser.parse_args()
    portable = args.action in ("install", "uninstall", "default")
    user = Path.home() / ".local"
    if sys.platform == "win32":
        user = Path(os.getenv("LOCALAPPDATA", Path.home() / "AppData/Local")) / "Programs/imtools"
    base = args.prefix or (user if portable else Path("/usr/local"))
    args.bindir = args.bindir or base / "bin"
    xdg = os.getenv("XDG_DATA_HOME") if portable and not args.prefix and sys.platform.startswith("linux") else None
    args.datadir = args.datadir or (Path(xdg) if xdg else base / "share")
    if args.action == "default":
        choose_default(args)
    elif portable:
        suite(args)
    elif args.action in ("install-app", "uninstall-app"):
        macos_group(args)
    elif args.action.endswith("desktop"):
        desktop(args)
    else:
        app(args)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, ExpatError, plistlib.InvalidFileException, subprocess.CalledProcessError) as error:
        sys.exit(f"package.py: {error}")
