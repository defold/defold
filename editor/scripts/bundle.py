#!/usr/bin/env python
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import time
import os
import os.path as path
import stat
import sys
import optparse
import platform
import re
import shutil
import subprocess
import zipfile
import tarfile
import configparser
import datetime
import fnmatch
import urllib
import urllib.parse
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', '..', 'scripts'))
sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', '..', 'build_tools'))

# TODO: collect common functions in a more suitable reusable module
try:
    sys.dont_write_bytecode = True
    import build_private
except Exception as e:
    class build_private(object):
        @classmethod
        def get_tag_suffix(self):
            return ''
finally:
    sys.dont_write_bytecode = False

# defold/build_tools
import run
import http_cache
import codesigning
import sdk


DEFAULT_ARCHIVE_DOMAIN=os.environ.get("DM_ARCHIVE_DOMAIN", "d.defold.com")

java_version = sdk.VERSION_EDITOR_JDK

NOTARIZATION_TIMEOUT_SECONDS = 20 * 60
NOTARIZATION_COMMAND_TIMEOUT_SECONDS = 5 * 60
NOTARIZATION_MAX_ATTEMPTS = 5
NOTARIZATION_RETRY_DELAY_SECONDS = 15

REQUIRED_ANDROID_VKQUALITY_FILES = (
    "libexec/armv7-android/libvkquality.so",
    "libexec/arm64-android/libvkquality.so",
    "libexec/x86_64-android/libvkquality.so",
)

platform_to_java = {'x86_64-linux': 'x64_linux',
                    'x86_64-macos': 'x64_mac',
                    'arm64-macos': 'aarch64_mac',
                    'x86_64-win32': 'x64_windows'}

def current_platform():
    system = platform.system()
    machine = platform.machine()
    if system == "Linux":
        if machine == 'aarch64':
            return "arm64-linux"
        else:
            return "x86_64-linux"
    elif system == "Darwin":
        if machine in ['aarch64', 'arm64']:
            return "arm64-macos"
        else:
            return "x86_64-macos"
    else:
        return "x86_64-win32"

def has_rosetta():
    arch_cmd = shutil.which('arch')
    if not arch_cmd:
        return False
    try:
        result = subprocess.run([arch_cmd, '-x86_64', '/usr/bin/true'], stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
    except Exception:
        return False
    return result.returncode == 0

def supported_platforms():
    current = current_platform()
    supported = {current}
    if current == 'arm64-macos':
        supported.add('x86_64-macos')
    return supported

def supported_build_platforms():
    if current_platform() == 'x86_64-linux':
        return set(platform_to_java)
    return supported_platforms()

def platform_is_macos(platform):
    return platform.endswith("-macos")

def platform_is_windows(platform):
    return platform.endswith("-win32")

def platform_is_linux(platform):
    return platform.endswith("-linux")

def log(msg):
    print(msg)
    sys.stdout.flush()
    sys.stderr.flush()

def mkdirs(path):
    if not os.path.exists(path):
        os.makedirs(path)

def extract_tar(file, path):
    run.command(['tar', '-C', path, '-xzf', file])

def extract_zip(file, path):
    if sys.platform == 'darwin':
        # We use the system unzip command for macOS because zip (and
        # others) on macOS has special handling of ._ files that
        # contain additional HFS+ attributes. See for example:
        # http://superuser.com/questions/61185/why-do-i-get-files-like-foo-in-my-tarball-on-os-x
        run.command(['unzip', file, '-d', path])
    else:
        with zipfile.ZipFile(file, 'r') as zf:
            zf.extractall(path)

def extract(file, path):
    log('Extracting %s to %s' % (file, path))
    if fnmatch.fnmatch(file, "*.tar.gz-*"):
        extract_tar(file, path)
    elif fnmatch.fnmatch(file, "*.zip-*"):
        extract_zip(file, path)
    else:
        assert False, "Don't know how to extract " + file

def progress_bar(label, count, total, url, width=40):
    is_tty = sys.stdout.isatty()
    if is_tty:
        percent = count / total if total else 0
        filled = int(width * percent)
        bar = '[%s%s]' % ('#' * filled, '.' * (width - filled))
        done = total and count >= total
        suffix = " ✅" if done else ""
        sys.stdout.write(f"\r{label} {bar} {percent:6.2%}{suffix}")
        sys.stdout.flush()
        if done:
            sys.stdout.write("\n")
            sys.stdout.flush()
    else:
        log('Downloading %s %.2f%%' % (url, 100 * count / float(total)))

def download(label, url):
    label = 'Downloading %s...' % label
    path = http_cache.download(url, lambda count, total: progress_bar(label, count, total, url))
    if not path:
        log('Failed to download %s' % url)
        sys.exit(5)
    return path

def ziptree(path, outfile, directory = None):
    # Directory is similar to -C in tar

    zip = zipfile.ZipFile(outfile, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6)
    for root, dirs, files in os.walk(path):
        for f in files:
            p = os.path.join(root, f)
            an = p
            if directory:
                an = os.path.relpath(p, directory)
            zip.write(p, an)

    zip.close()
    return outfile

def gz_tree(path, outfile, directory=None):
    # compress files and folders in path to outfile using tar:gz compression

    archive = tarfile.open(outfile, 'w:gz')
    for root, dirs, files in os.walk(path):
        for f in files:
            p = os.path.join(root, f)
            an = p
            if directory:
                an = os.path.relpath(p, directory)
            archive.add(p, an)

    archive.close()
    return outfile


def _get_tag_name(version, channel): # from build.py
    if channel and channel != 'stable' and not channel.startswith('editor-'):
        channel = '-' + channel
    else:
        channel = ''

    suffix = build_private.get_tag_suffix() # E.g. '' or 'switch'
    if suffix:
        suffix = '-' + suffix

    return '%s%s%s' % (version, channel, suffix)

def git_sha1_from_version_file(options):
    """ Gets the version number and checks if that tag exists """
    with open('../VERSION', 'r', encoding='utf-8') as version_file:
        version = version_file.read().strip()

    tag_name = _get_tag_name(version, options.channel)

    process = subprocess.Popen(['git', 'rev-list', '-n', '1', tag_name], stdout = subprocess.PIPE, stderr = subprocess.DEVNULL)
    out, err = process.communicate()
    if process.returncode != 0:
        log("Unable to find git sha from tag=%s" % tag_name)
        return None

    if isinstance(out, (bytes, bytearray)):
        out = str(out, encoding='utf-8')
    return out.strip()

def git_sha1(ref = 'HEAD'):
    try:
        return run.command(['git', 'rev-parse', ref])
    except Exception as e:
        sys.exit("Unable to find git sha from ref: %s" % (ref))

def remove_readonly_retry(function, path, excinfo):
    try:
        os.chmod(path, stat.S_IWRITE)
        function(path)
    except Exception as e:
        log("Failed to remove %s, error %s" % (path, e))

def rmtree(path):
    if os.path.exists(path):
        shutil.rmtree(path, onerror=remove_readonly_retry)

def launcher_path(options, platform, launcher_name):
    file_name = launcher_name + get_exe_suffix(platform)
    if options.launcher:
        if launcher_name == "launcher":
            return options.launcher
        return path.join(path.dirname(options.launcher), file_name)
    elif options.engine_sha1:
        launcher_version = options.engine_sha1
        launcher_url = 'https://%s/archive/%s/engine/%s/%s' % (options.archive_domain, launcher_version, platform, file_name)
        launcher = download("Launcher", launcher_url)
        return launcher
    else:
        return path.join(os.environ['DYNAMO_HOME'], "bin", platform, file_name)

def jdk_archive_url(platform, image_type):
    jdk_platform = platform_to_java.get(platform)
    if not jdk_platform:
        raise ValueError("Unsupported platform for JDK download: %s" % platform)
    version = urllib.parse.quote(java_version)
    platform = urllib.parse.quote(jdk_platform)
    extension = "zip" if "windows" in jdk_platform else "tar.gz"
    major_version = java_version.split('.')[0].split('+')[0]
    artifact_version = java_version.replace('+', '_')
    return 'https://github.com/adoptium/temurin%s-binaries/releases/download/jdk-%s/OpenJDK%sU-%s_%s_hotspot_%s.%s' % (major_version, version, major_version, image_type, platform, artifact_version, extension)

def get_jdk(platform):
    archive = download("JDK for %s" % platform, jdk_archive_url(platform, 'jdk'))
    log("Extracting JDK for %s" % platform)
    path = "build/jdk/%s" % platform
    rmtree(path)
    mkdirs(path)
    extract(archive, path)
    if platform_is_macos(platform):
        return '%s/jdk-%s/Contents/Home' % (path, java_version)
    else:
        return '%s/jdk-%s' % (path, java_version)

def get_jmods(platform):
    archive = download("JMODs for %s" % platform, jdk_archive_url(platform, 'jmods'))
    directory = 'build/jmods/%s' % platform
    rmtree(directory)
    mkdirs(directory)
    extract(archive, directory)
    jmods = path.join(directory, 'jdk-%s-jmods' % java_version)
    # A missing module path can make jlink fall back to the host runtime image.
    if not path.isfile(path.join(jmods, 'java.base.jmod')):
        raise Exception("Target JMODs are missing java.base.jmod: %s" % jmods)
    return jmods

def create_runtime(jdk, platform, output):
    args = ['%s/bin/jlink' % jdk, '@jlink-options']
    if platform != current_platform():
        args.append('--module-path=%s' % get_jmods(platform))
    args.append('--output=%s' % output)
    run.command(args)

def invoke_lein(args, jdk_path=None, **kwargs):
    # this weird dance with env and bash instead of supplying env kwarg to run.command is needed for the build script to work on windows
    jdk_path = jdk_path or os.environ['JAVA_HOME']
    return run.command(['env', 'JAVA_CMD=%s/bin/java' % jdk_path, 'LEIN_HOME=build/lein', 'bash', './scripts/lein'] + args, **kwargs)

def invoke_zip_parallel(args, jdk_path=None):
    return invoke_lein(['with-profile', 'zip-parallel', 'run', '-m', 'editor.zip-parallel'] + args, jdk_path=jdk_path)

def read_merged_project_value(profile, key, jdk_path=None):
    """Print a value from the Leiningen project after profile merging.

    Leiningen does not provide a small built-in task for printing an arbitrary
    merged project key. `update-in` applies the function before running the
    following task, so using `clojure.core/prn` lets us capture the value while
    `version` gives Leiningen a cheap task to run afterwards.
    """
    return invoke_lein(['with-profile', profile, 'update-in', key, 'clojure.core/prn', '--', 'version'], jdk_path=jdk_path)

def parse_lein_string(value):
    for line in value.splitlines():
        line = line.strip()
        if line.startswith('"'):
            return json.loads(line)
    raise Exception("Unable to parse Leiningen string from output:\n%s" % value)

def parse_lein_regexes(value):
    for line in value.splitlines():
        regexes = re.findall(r'#"([^"]*)"', line)
        if regexes:
            return regexes
    raise Exception("Unable to parse Leiningen regexes from output:\n%s" % value)

def write_docs(docs_dir, jdk_path=None):
    temp_dir = tempfile.mkdtemp()
    try:
        invoke_lein(['with-profile', 'docs', 'run', '-m', 'editor.docs', temp_dir], jdk_path)
        source = path.join(temp_dir, 'editor.apidoc')
        target = path.join(docs_dir, 'editor.apidoc')
        with open(source, 'rb') as f:
            source_bytes = f.read()
        target_bytes = None
        if path.isfile(target):
            with open(target, 'rb') as f:
                target_bytes = f.read()
        if source_bytes != target_bytes:
            os.makedirs(docs_dir, exist_ok=True)
            shutil.copyfile(source, target)
    finally:
        shutil.rmtree(temp_dir)

def get_exe_suffix(platform):
    return ".exe" if 'win32' in platform else ""

def remove_platform_files_from_archive(platform, jar, jdk=None):
    start_time = time.perf_counter()
    zin = zipfile.ZipFile(jar, 'r')
    files = zin.namelist()
    files_to_remove = set()

    # Compiler libraries run on the editor host, including when building for other targets.
    other_platform_lib_pattern = re.compile(
        r"^lib/(?!%s/)(?:x86_64|arm64)-(?:linux|macos|win32)/" % re.escape(platform))

    # find files to remove from libexec/*
    libexec_platform = "libexec/" + platform
    _unpack_platform = "_unpack/" + platform
    for file in files:
        if other_platform_lib_pattern.match(file):
            files_to_remove.add(file)
        if file.startswith("libexec"):
            # don't remove any folders
            if file.endswith("/"):
                continue
            # don't touch anything for the current platform
            if file.startswith(libexec_platform):
                continue
            # don't touch any of the dmengine files
            if "dmengine" in file:
                continue
            # don't remove the cross-platform bundletool-all.jar
            if "bundletool-all.jar" in file:
                continue
            # keep Android VkQuality native libraries; Bob needs these when bundling
            # Vulkan-enabled Android apps from any desktop editor.
            if file in REQUIRED_ANDROID_VKQUALITY_FILES:
                continue
            # anything else should be removed
            files_to_remove.add(file)
        # keep files needed only for this particular platform (+ shared files in '_defold' and 'shared')
        if file.startswith("_unpack"):
            # don't touch '_unpack/'
            if file == "_unpack/":
                continue
            # don't touch anything for the current platform
            if file.startswith(_unpack_platform):
                continue
            # keep shared files
            if file.startswith("_unpack/shared"):
                continue
            # keep _defold folder
            if file.startswith("_unpack/_defold"):
                continue
            # anything else should be removed
            files_to_remove.add(file)


    # find libs to remove in the root folder
    for file in files:
        if "/" not in file:
            if platform in ["x86_64-macos", "arm64-macos"] and (file.endswith(".so") or file.endswith(".dll")):
                files_to_remove.add(file)
            elif platform in ["x86_64-win32"] and (file.endswith(".so") or file.endswith(".dylib")):
                files_to_remove.add(file)
            elif platform in ["x86_64-linux", "arm64-linux"]  and (file.endswith(".dll") or file.endswith(".dylib")):
                files_to_remove.add(file)

    # Always rewrite the jar here, even when Leiningen already excluded all
    # platform-specific files. The final editor package historically contained
    # a Python-rewritten jar, and keeping that ZIP layout stable avoids changing
    # macOS signing/notarization inputs while moving most filtering to uberjar.
    scan_time = time.perf_counter() - start_time
    if not files_to_remove:
        zin.close()
        log("No platform-specific files to remove from %s after %.3fs scan; keeping existing jar" %
            (jar, scan_time))
        return

    log("Warning: removing %d platform-specific files from %s after %.3fs scan" %
        (len(files_to_remove), jar, scan_time))
    rewrite_start_time = time.perf_counter()
    newjar = jar + "_new"
    zin.close()
    if os.path.exists(newjar):
        os.remove(newjar)
    removals_file = jar + "_remove"
    with open(removals_file, 'w') as f:
        for file in sorted(files_to_remove):
            f.write(file + "\n")
    try:
        invoke_zip_parallel(['filter-jar', jar, newjar, removals_file], jdk_path=jdk)
    except BaseException:
        if os.path.exists(newjar):
            os.remove(newjar)
        raise
    finally:
        if os.path.exists(removals_file):
            os.remove(removals_file)

    # switch to jar without removed files
    os.remove(jar)
    os.rename(newjar, jar)
    rewrite_time = time.perf_counter() - rewrite_start_time
    log("Removed %d platform-specific files from %s in %.3fs (scan %.3fs, rewrite %.3fs)" %
        (len(files_to_remove), jar, time.perf_counter() - start_time, scan_time, rewrite_time))


def validate_android_vkquality_files(jar):
    with zipfile.ZipFile(jar, 'r') as zf:
        entries = set(zf.namelist())
    missing = [file for file in REQUIRED_ANDROID_VKQUALITY_FILES if file not in entries]
    if missing:
        raise Exception("Editor Bob package is missing required Android VkQuality files: %s" %
                        ", ".join(missing))


def create_project_jar(jdk):
    """Package compiled classes and resources for all staged platforms once."""
    log("Creating common editor project jar...")
    jar_output = invoke_lein(['with-profile', 'release,uberjar', 'jar'], jdk_path=jdk)
    jar_output_match = re.search(r'Created (.*\.jar)', jar_output)
    if not jar_output_match:
        raise Exception("Unable to determine editor jar from Leiningen output:\n%s" % jar_output)
    return jar_output_match.group(1)


def create_standalone_editor_jar(jdk, platform, project_jar):
    """Combine the common project jar with target dependencies and exclusions."""
    profile = 'release,%s,uberjar' % platform
    log("Creating uberjar for platform %s..." % platform)
    standalone_jar = path.join('target', parse_lein_string(read_merged_project_value(profile, ':uberjar-name', jdk)))
    exclusions = parse_lein_regexes(read_merged_project_value(profile, ':uberjar-exclusions', jdk))
    exclusions_file = 'target/parallel-uberjar-exclusions.edn'
    with open(exclusions_file, 'w') as f:
        json.dump(exclusions, f)
    classpath = invoke_lein(['with-profile', 'release,%s' % platform, 'classpath'], jdk_path=jdk)
    jars = [project_jar] + [jar_path for jar_path in classpath.split(os.pathsep) if jar_path.endswith('.jar')]
    invoke_zip_parallel(['create-standalone-jar', standalone_jar, exclusions_file] + jars, jdk_path=jdk)
    return standalone_jar


def prepare_bundle(jdk, platform, options, project_jar, tmp_dir):
    log("Building editor for %s using the %s JDK..." % (platform, current_platform()))
    jar_file = create_standalone_editor_jar(jdk, platform, project_jar)
    log("Creating bundle for platform %s..." % platform)
    is_mac = platform_is_macos(platform)
    if is_mac:
        resources_dir = os.path.join(tmp_dir, 'Defold.app/Contents/Resources')
        packages_dir = os.path.join(tmp_dir, 'Defold.app/Contents/Resources/packages')
        bundle_dir = os.path.join(tmp_dir, 'Defold.app')
        exe_dir = os.path.join(tmp_dir, 'Defold.app/Contents/MacOS')
        icon = 'logo.icns'
    else:
        resources_dir = os.path.join(tmp_dir, 'Defold')
        packages_dir = os.path.join(tmp_dir, 'Defold/packages')
        bundle_dir = os.path.join(tmp_dir, 'Defold')
        exe_dir = os.path.join(tmp_dir, 'Defold')
        icon = 'logo_blue.png'

    mkdirs(tmp_dir)
    mkdirs(bundle_dir)
    mkdirs(exe_dir)
    mkdirs(resources_dir)
    mkdirs(packages_dir)

    if is_mac:
        shutil.copy('bundle-resources/Info.plist', '%s/Contents' % bundle_dir)
        shutil.copy('bundle-resources/Assets.car', resources_dir)
        shutil.copy('bundle-resources/document_legacy.icns', resources_dir)
    if icon:
        shutil.copy('bundle-resources/%s' % icon, resources_dir)

    # creating editor config file
    config = configparser.ConfigParser()
    config.read('bundle-resources/config')
    config.set('build', 'editor_sha1', options.editor_sha1)
    config.set('build', 'engine_sha1', options.engine_sha1 or '')
    config.set('build', 'version', options.version)
    config.set('build', 'time', datetime.datetime.now().isoformat())
    config.set('build', 'archive_domain', options.archive_domain)

    if options.channel:
        config.set('build', 'channel', options.channel)

    with open('%s/config' % resources_dir, 'w') as f:
        config.write(f)

    defold_jar = '%s/defold-%s.jar' % (packages_dir, options.editor_sha1)
    shutil.copy(jar_file, defold_jar)

    # strip tools and libs for the platforms we're not currently bundling
    remove_platform_files_from_archive(platform, defold_jar, jdk)
    validate_android_vkquality_files(defold_jar)

    # copy editor executable (the launcher)
    launcher = launcher_path(options, platform, "launcher")
    defold_exe = '%s/Defold%s' % (exe_dir, get_exe_suffix(platform))
    shutil.copy(launcher, defold_exe)
    if not platform_is_windows(platform):
        run.command(['chmod', '+x', defold_exe])

    if platform_is_windows(platform):
        console_launcher = launcher_path(options, platform, "launcher_console")
        shutil.copy(console_launcher, '%s/Defold-console.exe' % exe_dir)

    # use jlink to generate a custom Java runtime to bundle with the editor
    packages_jdk = '%s/jdk-%s' % (packages_dir, java_version)
    create_runtime(jdk, platform, packages_jdk)
    return bundle_dir

def create_bundles(jdk, options, project_jar):
    mkdirs('target/editor')
    platforms = list(options.target_platform)
    host = current_platform()

    def build_remaining():
        for platform in platforms:
            rmtree('tmp')
            bundle_dir = prepare_bundle(jdk, platform, options, project_jar, 'tmp')
            if platform_is_macos(platform) and not platform_is_macos(host):
                # Preserve modes and symlinks when handing the unsigned app to a Mac.
                prepared_dir = 'target/editor/prepared'
                mkdirs(prepared_dir)
                archive_file = path.join(prepared_dir, 'Defold-%s.tar' % platform)
                log("Preparing '%s' for macOS signing and packaging" % archive_file)
                with tarfile.open(archive_file, 'w') as archive:
                    archive.add(bundle_dir, arcname='Defold.app')
            else:
                finish_bundle(bundle_dir, platform, options)

    # Leiningen shares its outputs between targets. Only overlap signing and
    # archiving a private copy of the complete Windows bundle with other work.
    windows = 'x86_64-win32'
    if host == 'x86_64-linux' and options.codesign and len(platforms) > 1 and platforms.count(windows) == 1:
        platforms.remove(windows)
        with tempfile.TemporaryDirectory(prefix='defold-win32-', dir='target') as stage, \
                ThreadPoolExecutor(max_workers=1) as executor:
            bundle_dir = prepare_bundle(jdk, windows, options, project_jar, stage)
            signed = executor.submit(finish_bundle, bundle_dir, windows, options)
            build_remaining()
            signed.result()
    else:
        build_remaining()

def materialize_symlinks(directory):
    for root, dirs, files in os.walk(directory):
        for name in dirs + files:
            filename = path.join(root, name)
            if path.islink(filename):
                target = path.realpath(filename, strict=True)
                os.unlink(filename)
                if path.isdir(target):
                    shutil.copytree(target, filename)
                else:
                    shutil.copy2(target, filename)

def finish_bundle(bundle_dir, platform, options):
    # Released updaters extract ZIP entries as regular files. Resolve links
    # before signing so the ZIP and DMG contain the same signed file contents.
    materialize_symlinks(bundle_dir)
    # Sign before creating either distributable, including the updater ZIP.
    if options.codesign:
        log("Signing for %s..." % platform)
        sign(bundle_dir, platform, options)
    else:
        log("Code signing disabled")

    # create final zip file
    zipfile = 'target/editor/Defold-%s.zip' % platform
    if os.path.exists(zipfile):
        os.remove(zipfile)
    log("Creating '%s' bundle from '%s'" % (zipfile, bundle_dir))

    # create additional bundle files
    if platform_is_linux(platform):
        gz_file = 'target/editor/Defold-%s.tar.gz' % platform
        if os.path.exists(gz_file):
            os.remove(gz_file)
        log("Creating '%s' bundle from '%s'" % (gz_file, bundle_dir))
        # Both compressors use one thread and read the same completed, signed
        # bundle. Join both workers before reusing its staging directory, even
        # if one archive fails. JAR creation has already finished at this point.
        with ThreadPoolExecutor(max_workers=2) as executor:
            archives = [executor.submit(ziptree, bundle_dir, zipfile, path.dirname(bundle_dir)),
                        executor.submit(gz_tree, bundle_dir, gz_file, path.dirname(bundle_dir))]
            for archive in archives:
                archive.result()
    else:
        ziptree(bundle_dir, zipfile, path.dirname(bundle_dir))
        if platform_is_macos(platform):
            log("Creating installer for platform %s..." % platform)
            create_dmg(bundle_dir, options, platform)

def finalize(options):
    if not platform_is_macos(current_platform()):
        raise ValueError('Finalizing prepared macOS bundles requires a Mac')
    if any(not platform_is_macos(platform) for platform in options.target_platform):
        raise ValueError('Only macOS bundles can be finalized')
    if len(options.target_platform) != len(set(options.target_platform)):
        raise ValueError('Duplicate macOS finalization targets')
    # Submit both targets before waiting so signing and notarization can overlap
    # preparation of the other app. Propagate worker failures to the CI job.
    with ThreadPoolExecutor(max_workers=2) as executor:
        futures = [executor.submit(finalize_platform, platform, options) for platform in options.target_platform]
        for future in as_completed(futures):
            future.result()

def finalize_platform(platform, options):
    log('Finalizing editor for %s...' % platform)
    archive_file = 'target/editor/prepared/Defold-%s.tar' % platform
    with tempfile.TemporaryDirectory(prefix='defold-finalize-%s-' % platform) as directory:
        with tarfile.open(archive_file, 'r') as archive:
            archive.extractall(directory, filter='data')
        bundle_dir = path.join(directory, 'Defold.app')
        config = configparser.ConfigParser()
        config.read(path.join(bundle_dir, 'Contents', 'Resources', 'config'))
        if config.get('build', 'editor_sha1') != options.editor_sha1:
            raise ValueError('Prepared bundle does not match this editor commit: %s' % archive_file)
        finish_bundle(bundle_dir, platform, options)
    log('Finished editor for %s' % platform)

def sign(bundle_dir, platform, options):
    if platform_is_macos(platform):
        # we need to sign the binaries in Resources folder manually as codesign of
        # the *.app will not process files in Resources
        jdk_dir = "jdk-%s" % java_version
        jdk_path = os.path.join(bundle_dir, "Contents", "Resources", "packages", jdk_dir)
        for exe in find_files(os.path.join(jdk_path, "bin"), "*"):
            codesigning.sign_file(platform, options, exe)
        for lib in find_files(os.path.join(jdk_path, "lib"), "*.dylib"):
            codesigning.sign_file(platform, options, lib)
        codesigning.sign_file(platform, options, os.path.join(jdk_path, "lib", "jspawnhelper"))
        codesigning.sign_file(platform, options, bundle_dir)
    elif platform_is_windows(platform):
        for jar in find_files(os.path.join(bundle_dir, "packages"), "*.jar"):
            codesigning.sign_windows_jar(options, jar)
        codesigning.sign_file(platform, options, os.path.join(bundle_dir, "Defold.exe"))
        codesigning.sign_file(platform, options, os.path.join(bundle_dir, "Defold-console.exe"))

def find_files(root_dir, file_pattern):
    matches = []
    for root, dirnames, filenames in os.walk(root_dir):
        for filename in filenames:
            fullname = os.path.join(root, filename)
            if fnmatch.fnmatch(filename, file_pattern):
                matches.append(fullname)
    return matches

def create_dmg(bundle_dir, options, platform):
    # setup
    dmg_dir = os.path.join("build", "dmg", platform)
    rmtree(dmg_dir)
    mkdirs(dmg_dir)

    # create file tree for the .dmg
    # It's important to use symlinks=True, otherwise notarization will fail
    # since copytree will resolve them while copying (making them no longer
    # signed)
    shutil.copytree(bundle_dir, '%s/Defold.app' % dmg_dir, symlinks=True)
    shutil.copy('bundle-resources/dmg_ds_store', '%s/.DS_Store' % dmg_dir)
    shutil.copytree('bundle-resources/dmg_background', '%s/.background' % dmg_dir)
    run.command(['ln', '-sf', '/Applications', '%s/Applications' % dmg_dir])

    # create dmg
    dmg_file = os.path.join("target/editor", "Defold-%s.dmg" % platform)
    if os.path.exists(dmg_file):
        os.remove(dmg_file)
    run.command(['hdiutil', 'create', '-fs', 'JHFS+', '-volname', 'Defold', '-format', 'UDZO',
                 '-imagekey', 'zlib-level=9', '-srcfolder', dmg_dir, dmg_file])

    # sign the dmg
    if options.codesign:
        codesigning.sign_macos_dmg(options, dmg_file)
        notarize_dmg(dmg_file, options, platform)

def run_notarization_command(args, password, timeout):
    operation = ' '.join(args[:3])
    try:
        result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        # TimeoutExpired includes the command, which contains the app password.
        raise RuntimeError('%s timed out after %.0fs' % (operation, timeout)) from None
    except OSError as error:
        raise RuntimeError('Unable to run %s: %s' % (operation, error.strerror)) from None

    output = result.stdout.replace(password, '***')
    if result.returncode:
        details = (result.stderr or result.stdout).strip().replace(password, '***')
        raise RuntimeError('%s exited with code %d: %s' % (operation, result.returncode, details))
    return output

# https://developer.apple.com/documentation/security/notarizing_macos_software_before_distribution/customizing_the_notarization_workflow?language=objc
def notarize(app, notarization_username, notarization_password, notarization_team_id, platform):
    deadline = time.monotonic() + NOTARIZATION_TIMEOUT_SECONDS
    submission_id = None
    auth = ['--apple-id', notarization_username, '--password', notarization_password]
    if notarization_team_id:
        auth.extend(['--team-id', notarization_team_id])
    notarytool = ['xcrun', 'notarytool']
    json_options = ['--output-format', 'json', '--no-progress'] + auth

    def context():
        suffix = ' submission %s' % submission_id if submission_id else ''
        return '[%s] Notarization%s' % (platform, suffix)

    def remaining_time():
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError('%s exceeded the %ds deadline' % (context(), NOTARIZATION_TIMEOUT_SECONDS))
        return remaining

    def invoke(args, wait=False, json_output=True, attempts=NOTARIZATION_MAX_ATTEMPTS):
        for attempt in range(1, attempts + 1):
            remaining = remaining_time()
            timeout = remaining if wait else min(remaining, NOTARIZATION_COMMAND_TIMEOUT_SECONDS)
            command = args + ['--timeout', str(max(1, int(remaining)))] if wait else args
            try:
                output = run_notarization_command(command, notarization_password, timeout)
                if not json_output:
                    return output
                result = json.loads(output)
                if not isinstance(result, dict):
                    raise ValueError('Expected a JSON object from notarytool')
                return result
            except (RuntimeError, ValueError) as error:
                message = '%s: %s attempt %d/%d failed: %s' % (context(), args[2], attempt, attempts, error)
                log(message)
                if attempt == attempts:
                    raise RuntimeError(message) from None
                time.sleep(min(NOTARIZATION_RETRY_DELAY_SECONDS, remaining_time()))

    log('[%s] Submitting %s for notarization' % (platform, app))
    result = invoke(notarytool + ['submit'] + json_options + [app])
    submission_id = result.get('id')
    if not isinstance(submission_id, str) or not submission_id:
        raise RuntimeError('[%s] Notary submission returned no submission ID' % platform)
    log('%s: waiting for completion' % context())

    # Retry failures against this submission ID rather than uploading the app again.
    result = invoke(notarytool + ['wait'] + json_options + [submission_id], wait=True)
    status = result.get('status')
    if status != 'Accepted':
        if status in ('Invalid', 'Rejected'):
            try:
                details = invoke(notarytool + ['log'] + json_options + [submission_id], attempts=1)
                log('%s: rejection log\n%s' % (context(), json.dumps(details, indent=2)))
            except (RuntimeError, TimeoutError) as error:
                log('%s: could not retrieve rejection log: %s' % (context(), error))
        raise RuntimeError('%s did not succeed: status=%r' % (context(), status))

    log('%s accepted; stapling %s' % (context(), app))
    invoke(['xcrun', 'stapler', 'staple', app], json_output=False)
    log('%s succeeded' % context())

def notarize_dmg(app, options, platform):
    username = options.notarization_username
    password = options.notarization_password
    team_id = options.notarization_itc_provider
    if not username or not password:
        raise ValueError('[%s] You must provide a notarization username and password' % platform)
    notarize(app, username, password, team_id, platform)

def place_release_notes(options):
    # Must run before prerelease: stages the notes onto the classpath (resources/,
    # like editor.css). Best-effort, cleared each build so only this version ships.
    dest_dir = os.path.join('resources', 'release-notes')
    rmtree(dest_dir)
    notes_src = os.path.join('..', 'releasenotes', '%s.json' % options.version)
    if os.path.exists(notes_src):
        mkdirs(dest_dir)
        shutil.copy(notes_src, os.path.join(dest_dir, '%s.json' % options.version))
        log("Staged release notes: %s" % notes_src)
    else:
        log("No release notes at %s; bundling none" % notes_src)

def build(options):
    place_release_notes(options)
    host = current_platform()
    jdk = get_jdk(host)
    # AOT compilation loads build-host natives. Prepare all targets together so
    # init's clean task runs only once; each bundle filters out the other natives.
    platforms = list(dict.fromkeys(options.target_platform + [host]))
    init_editor(options, platforms, jdk)
    invoke_lein(['with-profile', '+ns-batch-builder', 'run', '-m', 'editor.ns-batch-builder', 'resources/sorted_clojure_ns_list.edn'], jdk_path=jdk)
    if options.skip_tests:
        log("Skipping tests.")
    else:
        run_tests(jdk)
    # init already prepared protobufs and stylesheets. Tests and docs may have
    # added outputs, so only reuse preparation when tests were skipped.
    prerelease_task = 'prerelease-prepared' if options.skip_tests else 'prerelease'
    invoke_lein([prerelease_task], jdk_path=jdk)
    project_jar = create_project_jar(jdk)
    create_bundles(jdk, options, project_jar)

def init_editor(options, platforms, jdk):
    init_command = ['with-profile', '+release', 'init',
                    options.engine_sha1 or 'dynamo-home',
                    options.archive_domain] + platforms
    invoke_lein(init_command, jdk_path=jdk)

def run_tests(jdk):
    with ThreadPoolExecutor(max_workers=1) as executor:
        cljfmt_check = executor.submit(invoke_lein, ['cljfmt', 'check'], jdk_path=jdk, silent=True)
        if os.environ.get('DEFOLD_EDITOR_SKIP_REFLECTION_CHECK') == '1':
            log("Skipping reflection check.")
        else:
            invoke_lein(['with-profile', '+headless', 'check-and-exit'], jdk_path=jdk)
        test_args = ['with-profile', '+headless', 'test']
        if os.environ.get('DEFOLD_EDITOR_SKIP_ARCHIVED_ENGINE_TESTS') == '1':
            log("Skipping tests that need an archived engine.")
            test_args.append(':no-archived-engine')
        invoke_lein(test_args, jdk_path=jdk)
        # test that docs can be successfully produced
        write_docs('target/docs', jdk_path=jdk)
        try:
            log(cljfmt_check.result())
        except SystemExit as e:
            # run.command exits while handling ExecException, which retains the output.
            log(e.__context__.output)
            raise

def test(options):
    for platform in options.target_platform:
        log("Testing editor for %s..." % platform)
        jdk = get_jdk(platform)
        init_editor(options, [platform], jdk)
        invoke_lein(['run', '-m', 'editor.ns-batch-builder', 'resources/sorted_clojure_ns_list.edn'], jdk_path=jdk)
        run_tests(jdk)

if __name__ == '__main__':
    allowed_commands = {'build', 'docs', 'test', 'finalize'}
    usage = '''%prog [options] command(s)

Commands:
  build                 Build editor
  finalize              Sign and package prepared macOS apps on a Mac
  docs                  Produce docs (editor.apidoc)
  test                  Run editor tests'''

    parser = optparse.OptionParser(usage)

    parser.add_option('--platform', dest='target_platform',
                      default = None,
                      action = 'append',
                      choices = ['x86_64-linux', 'arm64-macos', 'x86_64-macos', 'x86_64-win32'],
                      help = 'Target platform to create editor bundle for. Specify multiple times for multiple platforms')

    parser.add_option('--version', dest='version',
                      default = None,
                      help = 'Version to set in editor config when creating the bundle')

    parser.add_option('--channel', dest='channel',
                      default = None,
                      help = 'Channel to set in editor config when creating the bundle')

    parser.add_option('--archive-domain', dest='archive_domain',
                      default = DEFAULT_ARCHIVE_DOMAIN,
                      help = 'Domain to set in the editor config where builds are archived. Default is %s' % DEFAULT_ARCHIVE_DOMAIN)

    parser.add_option('--engine-artifacts', dest='engine_artifacts',
                      default = 'auto',
                      help = "Which engine artifacts to use when building. Can be 'auto', 'dynamo-home', 'archived', 'archived-stable' or a sha1.")

    parser.add_option('--launcher', dest='launcher',
                      default = None,
                      help = 'Specific local launcher to use when creating the bundle, e.g. "../engine/tools/build/src/launcher/launcher". Useful when testing.')

    parser.add_option('--skip-tests', dest='skip_tests',
                      action = 'store_true',
                      default = False,
                      help = 'Skip tests when building')

    parser.add_option('--codesign', dest='codesign',
                      action = 'store_true',
                      default = False,
                      help = 'Enable code signing when bundling')

    parser.add_option('--codesigning-identity', dest='codesigning_identity',
                      default = 'Developer ID Application: Stiftelsen Defold Foundation (26PW6SVA7H)',
                      help = 'Codesigning identity for macOS')

    parser.add_option('--codesigning-entitlements', dest='codesigning_entitlements',
                      default = './scripts/entitlements.plist',
                      help = 'Codesigning entitlements for macOS')

    parser.add_option('--gcloud-projectid', dest='gcloud_projectid',
                      default = None,
                      help = 'Google Cloud project id where key ring is stored')

    parser.add_option('--gcloud-location', dest='gcloud_location',
                      default = None,
                      help = 'Google cloud region where key ring is located')

    parser.add_option('--gcloud-keyringname', dest='gcloud_keyringname',
                      default = None,
                      help = 'Google Cloud key ring name')

    parser.add_option('--gcloud-keyname', dest='gcloud_keyname',
                      default = None,
                      help = 'Google Cloud key name')

    parser.add_option('--gcloud-certfile', dest='gcloud_certfile',
                      default = None,
                      help = 'Google Cloud certificate chain file')

    parser.add_option('--gcloud-keyfile', dest='gcloud_keyfile',
                      default = None,
                      help = 'Google Cloud service account key file')

    parser.add_option('--docs-dir',
                      default = 'target/docs',
                      dest = 'docs_dir',
                      help = 'Path to directory for docs output')

    parser.add_option('--notarization-username', dest='notarization_username',
                      default = None,
                      help = 'Username to use when sending the editor for notarization')

    parser.add_option('--notarization-password', dest='notarization_password',
                      default = None,
                      help = 'Password to use when sending the editor for notarization')

    parser.add_option('--notarization-itc-provider', dest='notarization_itc_provider',
                      default = None,
                      help = 'Optional iTunes Connect provider to use when sending the editor for notarization')

    options, commands = parser.parse_args()

    if not commands:
        parser.error('No command specified')

    invalid_commands = [command for command in commands if command not in allowed_commands]
    if invalid_commands:
        parser.error('Unknown command(s): %s' % ', '.join(invalid_commands))

    if any(command in commands for command in ('build', 'test', 'finalize')):
        if not options.target_platform:
            parser.error('No platform specified')
        for command in ('build', 'test'):
            if command in commands:
                supported = supported_build_platforms() if command == 'build' else supported_platforms()
                unsupported = [platform for platform in options.target_platform if platform not in supported]
                if unsupported:
                    parser.error("Unsupported %s target(s): %s. Supported on this machine: %s." % (command, ", ".join(unsupported), ", ".join(sorted(supported))))
        if "test" in commands and current_platform() == 'arm64-macos' and 'x86_64-macos' in options.target_platform and not has_rosetta():
            parser.error('Testing x86_64-macos on arm64-macos requires Rosetta; building does not')

    if "build" in commands:
        if not options.version:
            parser.error('No version specified')

    options.editor_sha1 = git_sha1('HEAD')

    if options.engine_artifacts == 'auto':
        # If the VERSION file contains a version for which a tag
        # exists, then we're on a branch that uses a stable engine
        # (ie. master or branch based on master), so use that.
        # Otherwise use archived artifacts for HEAD.
        options.engine_sha1 = git_sha1_from_version_file(options) or git_sha1('HEAD')
    elif options.engine_artifacts == 'dynamo-home':
        options.engine_sha1 = None
    elif options.engine_artifacts == 'archived':
        options.engine_sha1 = git_sha1('HEAD')
    elif options.engine_artifacts == 'archived-stable':
        options.engine_sha1 = git_sha1_from_version_file(options)
        if not options.engine_sha1:
            log("Unable to find git sha from VERSION file")
            sys.exit(1)
    else:
        options.engine_sha1 = options.engine_artifacts

    log('Resolved engine_artifacts=%s to sha1=%s' % (options.engine_artifacts, options.engine_sha1))

    if "docs" in commands:
        write_docs(options.docs_dir)
    if "test" in commands:
        test(options)
    if "build" in commands:
        build(options)
    if "finalize" in commands:
        finalize(options)
