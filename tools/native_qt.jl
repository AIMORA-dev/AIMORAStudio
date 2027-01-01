# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
module NativeQt

using Downloads
using SHA
using TOML
include(joinpath(@__DIR__, "native_msvc.jl"))

function extract_archive(cmake::AbstractString, archive::AbstractString, destination::AbstractString)
    mkpath(destination)
    run(Cmd(Cmd([cmake, "-E", "tar", "xf", archive]); dir = destination))
    return nothing
end

struct QtPackage
    name::String
    version::String
    archives::Vector{String}
    dependencies::Vector{String}
end

function locked_version()
    text = read(joinpath(@__DIR__, "..", "dependencies", "qt-lock.json"), String)
    versions = collect(eachmatch(r"\"qt_version\"\s*:\s*\"(6\.\d+\.\d+)\"", text))
    length(versions) == 1 || error("The Qt lock must contain exactly one supported Qt version.")
    return String(only(versions).captures[1])
end

function sdk_root()
    base = if Sys.iswindows()
        get(ENV, "LOCALAPPDATA", joinpath(homedir(), "AppData", "Local"))
    elseif Sys.isapple()
        joinpath(homedir(), "Library", "Application Support")
    else
        get(ENV, "XDG_DATA_HOME", joinpath(homedir(), ".local", "share"))
    end
    return joinpath(base, "AIMORA", "Qt")
end

function host_kit(; compiler::String = "default")
    compiler in ("default", "mingw", "msvc") || error("Unknown Qt compiler selection: $compiler")
    (!Sys.iswindows() && compiler != "default") && error("Explicit Qt compiler selection is Windows-only.")
    if Sys.iswindows() && Sys.ARCH == :x86_64
        if compiler == "msvc"
            return (; host = "windows_x86", repository_suffix = "_msvc2022_64",
                package_suffix = "win64_msvc2022_64", directory = "msvc2022_64")
        end
        return (; host = "windows_x86", repository_suffix = "_mingw",
            package_suffix = "win64_mingw", directory = "mingw_64")
    elseif Sys.islinux() && Sys.ARCH in (:x86_64, :aarch64)
        arm = Sys.ARCH == :aarch64
        return (; host = arm ? "linux_arm64" : "linux_x64", repository_suffix = "",
            package_suffix = arm ? "linux_gcc_arm64" : "linux_gcc_64",
            directory = arm ? "gcc_arm64" : "gcc_64")
    elseif Sys.isapple() && Sys.ARCH in (:x86_64, :aarch64)
        return (; host = "mac_x64", repository_suffix = "",
            package_suffix = "clang_64", directory = "macos")
    end
    error("No automatic Qt kit for this host; use native-dev.jl --qt-root with a compatible manually provisioned kit.")
end

function xml_field(block::AbstractString, name::String)
    fields = collect(eachmatch(Regex("<" * name * ">(.*?)</" * name * ">", "s"), block))
    length(fields) <= 1 || error("Duplicate Qt package metadata field: $name")
    isempty(fields) && return ""
    text = strip(String(only(fields).captures[1]))
    if startswith(text, "<![CDATA[") && endswith(text, "]]>")
        return text[10:(end - 3)]
    end
    return replace(text, "&lt;" => "<", "&gt;" => ">", "&quot;" => "\"",
        "&apos;" => "'", "&amp;" => "&")
end

function verified_download(uri::String, destination::String, receipts::Vector{Dict{String, String}})
    checksum = strip(String(take!(Downloads.download(uri * ".sha256", IOBuffer()))))
    expected = lowercase(first(split(checksum)))
    occursin(r"^[0-9a-f]{64}$", expected) || error("Invalid SHA-256 metadata: $uri")
    digest(path) = open(io -> bytes2hex(sha256(io)), path)
    if !isfile(destination) || digest(destination) != expected
        println("Downloading ", basename(destination))
        partial = destination * ".partial"
        Downloads.download(uri, partial)
        digest(partial) == expected || error("Archive checksum mismatch: $uri")
        mv(partial, destination; force = true)
    end
    push!(receipts, Dict("uri" => uri, "sha256" => expected))
    return destination
end

function packages(repository::String, cache::String, receipts::Vector{Dict{String, String}})
    metadata = verified_download(repository * "/Updates.xml", cache, receipts)
    filesize(metadata) <= 16 * 1024 * 1024 || error("Qt metadata exceeds its size limit.")
    text = read(metadata, String)
    (occursin("<!DOCTYPE", text) || occursin("<!ENTITY", text)) &&
        error("External XML declarations are not accepted in Qt package metadata.")
    return [QtPackage(xml_field(block.match, "Name"), xml_field(block.match, "Version"),
        filter(!isempty, strip.(split(xml_field(block.match, "DownloadableArchives"), ','))),
        filter(!isempty, strip.(split(xml_field(block.match, "Dependencies"), ','))))
        for block in eachmatch(r"<PackageUpdate\s*>(.*?)</PackageUpdate>"s, text)]
end

function select_package(records::Vector{QtPackage}, name::String)
    selected = filter(package -> package.name == name, records)
    length(selected) == 1 || error("The locked Qt repository must contain exactly one $name package.")
    return only(selected)
end

function developer_environment(root::String; qt_root::String = "",
    compiler_relative_path::Union{Nothing, String} = nothing,
    compiler::String = get(ENV, "AIMORA_QT_COMPILER", "default"))
    host_kit(; compiler)
    version = locked_version()
    kit = isempty(qt_root) ? joinpath(abspath(root), version, host_kit(; compiler).directory) : abspath(qt_root)
    isfile(joinpath(kit, "lib", "cmake", "Qt6", "Qt6Config.cmake")) ||
        error("Incomplete Qt SDK: $kit. Run tools/install-native-qt.jl or supply --qt-root.")
    environment = Dict{String, String}(ENV)
    paths = String[joinpath(kit, "bin")]
    if Sys.iswindows() && (compiler == "msvc" || startswith(basename(kit), "msvc"))
        environment = msvc_environment(environment)
    elseif Sys.iswindows()
        receipt = joinpath(kit, "aimora-sdk-receipt.toml")
        compiler_path = if !isnothing(compiler_relative_path)
            compiler_relative_path
        elseif isfile(receipt)
            record = TOML.parsefile(receipt)
            get(record, "qt_version", "") == version || error("SDK receipt does not match the Qt lock.")
            get(record, "compiler_relative_path", "")
        elseif isfile(joinpath(kit, "aimora-sdk-receipt.json"))
            # Read only the legacy bootstrap's constrained compiler-path field.
            record = read(joinpath(kit, "aimora-sdk-receipt.json"), String)
            field = match(r"\"compiler_relative_path\"\s*:\s*\"(Tools/mingw\d+_64)\"", record)
            isnothing(field) ? "" : String(field.captures[1])
        else
            ""
        end
        if !isempty(compiler_path)
            occursin(r"^Tools/mingw\d+_64$", compiler_path) || error("Invalid SDK compiler path.")
            mingw_root = joinpath(abspath(root), split(compiler_path, '/')...)
            isfile(joinpath(mingw_root, "bin", "g++.exe")) || error("The matching MinGW compiler is missing.")
            pushfirst!(paths, joinpath(mingw_root, "bin"))
            environment["AIMORA_MINGW_ROOT"] = mingw_root
            environment["CC"] = joinpath(mingw_root, "bin", "gcc.exe")
            environment["CXX"] = joinpath(mingw_root, "bin", "g++.exe")
        elseif isnothing(Sys.which("cl")) && isnothing(Sys.which("g++"))
            error("Provide the Qt-compatible Windows compiler environment for this manually provisioned kit.")
        end
    end
    separator = Sys.iswindows() ? ';' : ':'
    environment["PATH"] = join(vcat(paths, split(get(environment, "PATH", ""), separator)), separator)
    environment["AIMORA_QT_ROOT"] = kit
    environment["Qt6_ROOT"] = kit
    environment["QT_PLUGIN_PATH"] = joinpath(kit, "plugins")
    environment["CMAKE_PREFIX_PATH"] = kit * separator * get(environment, "CMAKE_PREFIX_PATH", "")
    executable = joinpath(kit, "bin", Sys.iswindows() ? "qmake.exe" : "qmake")
    isfile(executable) || error("Qt's version-reporting executable is missing: $executable")
    reported = strip(read(setenv(Cmd([executable, "-query", "QT_VERSION"]), environment), String))
    reported == version || error("Installed Qt $reported does not match locked Qt $version.")
    if Sys.iswindows() && compiler != "default"
        specification = strip(read(setenv(Cmd([executable, "-query", "QMAKE_XSPEC"]), environment), String))
        expected = compiler == "msvc" ? "win32-msvc" : "win32-g++"
        specification == expected || error("Qt kit uses $specification, incompatible with selected $compiler compiler.")
    end
    return environment
end

function publish_sdk_receipt(validate_sdk::Function, receipt_path::String, receipt::AbstractDict)
    validate_sdk()
    partial = receipt_path * ".partial"
    open(io -> TOML.print(io, receipt), partial; write = true)
    Base.Filesystem.rename(partial, receipt_path)
    return receipt_path
end

# The Linux Qt package ships qmake's matching ICU libraries as a separate archive.
const KIT_ARCHIVES = r"^(qtbase-|qttools-|qttranslations-|icu-linux-|MinGW-.*-runtime\.7z$|d3dcompiler_|opengl32sw-)"

function install_sdk(root::String; compiler::String = get(ENV, "AIMORA_QT_COMPILER", "default"))
    cmake = Sys.which("cmake")
    isnothing(cmake) && error("Install CMake 3.28+ before provisioning Qt.")
    version = locked_version()
    host = host_kit(; compiler)
    root = abspath(root)
    cache = joinpath(root, ".downloads", host.host)
    mkpath(cache)
    receipts = Dict{String, String}[]
    release = "qt6_" * replace(version, "." => "")
    repository = "https://download.qt.io/online/qtsdkrepository/$(host.host)/desktop/$release/" *
        release * host.repository_suffix
    records = packages(repository, joinpath(cache, release * host.repository_suffix * "-Updates.xml"), receipts)
    package_id = "qt.qt6." * replace(version, "." => "")
    kit = select_package(records, package_id * "." * host.package_suffix)
    shaders = select_package(records, package_id * ".addons.qtshadertools." * host.package_suffix)
    qt_root = joinpath(root, version, host.directory)
    compiler_relative = ""
    compiler_version = ""
    selections = Tuple{String, QtPackage, Regex}[]
    if Sys.iswindows() && compiler != "msvc"
        dependencies = filter(id -> occursin(r"^qt\.tools\.win64_mingw\d+$", id), kit.dependencies)
        length(dependencies) == 1 || error("Qt does not identify one matching MinGW compiler.")
        compiler_id = only(dependencies)
        suffix = replace(compiler_id, "qt.tools.win64_mingw" => "")
        compiler_repository = "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/tools_mingw" * suffix
        compiler_package = select_package(packages(compiler_repository,
            joinpath(cache, "mingw" * suffix * "-Updates.xml"), receipts), compiler_id)
        compiler_relative = "Tools/mingw" * suffix * "_64"
        compiler_version = first(split(compiler_package.version, '-'))
        push!(selections, (compiler_repository, compiler_package, r"^mingw.*\.7z$"))
    end
    ownership = joinpath(root, ".aimora-qt-" * version)
    compiler_root = isempty(compiler_relative) ? "" : joinpath(root, split(compiler_relative, '/')...)
    if !isfile(ownership) && (ispath(qt_root) || (!isempty(compiler_root) && ispath(compiler_root)))
        error("An unmanaged SDK occupies this location. Select a separate --sdk-root.")
    end
    push!(selections, (repository, kit, KIT_ARCHIVES))
    push!(selections, (repository, shaders, r"^qtshadertools-.*\.7z$"))
    write(ownership, version * "\n")
    for (source, package, pattern) in selections
        archives = filter(name -> occursin(pattern, name), package.archives)
        isempty(archives) && error("No required archives found for $(package.name).")
        occursin(r"^[A-Za-z0-9_.+-]+$", package.version) || error("Invalid Qt package version.")
        for archive in archives
            occursin(r"^[A-Za-z0-9_.-]+\.7z$", archive) || error("Invalid Qt archive filename.")
            filename = package.version * archive
            downloaded = verified_download(source * "/" * package.name * "/" * filename,
                joinpath(cache, filename), receipts)
            entries = split(read(Cmd([cmake, "-E", "tar", "tf", downloaded]), String), '\n')
            for entry in entries
                path = replace(strip(entry), '\\' => '/')
                (startswith(path, "/") || occursin(r"^[A-Za-z]:", path) || ".." in split(path, '/')) &&
                    error("Unsafe path in Qt archive: $path")
            end
            extract_root = if startswith(package.name, "qt.tools.")
                root
            elseif startswith(archive, "icu-linux-")
                # Unlike qtbase, this archive contains bare library names.
                joinpath(qt_root, "lib")
            elseif occursin(r"^(MinGW-|d3dcompiler_|opengl32sw-)", archive)
                joinpath(qt_root, "bin")
            else
                qt_root
            end
            mkpath(extract_root)
            println("Extracting ", archive)
            extract_archive(cmake, downloaded, extract_root)
        end
    end
    write(joinpath(qt_root, "bin", "qt.conf"), "[Paths]\nPrefix=..\n")
    receipt = Dict("qt_version" => version, "host" => host.host,
        "compiler_relative_path" => compiler_relative, "compiler_version" => compiler_version,
        "archives" => receipts)
    receipt_path = joinpath(qt_root, "aimora-sdk-receipt.toml")
    # Validate the complete kit before publishing its new receipt.
    publish_sdk_receipt(receipt_path, receipt) do
        environment = developer_environment(root; qt_root, compiler_relative_path = compiler_relative, compiler)
        if Sys.iswindows() && compiler != "msvc"
            compiler_executable = joinpath(compiler_root, "bin", "g++.exe")
            strip(read(setenv(Cmd([compiler_executable, "-dumpfullversion"]), environment), String)) == compiler_version ||
                error("Installed MinGW does not match Qt's dependency metadata.")
        end
    end
    println("Installed verified Qt $version in $qt_root")
    return qt_root
end

function cli_error(exception)
    print(stderr, "Native Qt: ")
    if exception isa ProcessFailedException
        println(stderr, "a native setup command failed; inspect its output above.")
    else
        showerror(stderr, exception)
        println(stderr)
    end
    return 1
end

end
