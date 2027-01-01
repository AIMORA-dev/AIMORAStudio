# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
using Test
using TOML
include(joinpath(@__DIR__, "..", "tools", "native_qt.jl"))
include(joinpath(@__DIR__, "..", "tools", "studio_installation.jl"))

@testset "Linux SDK includes the ICU runtime used by qmake" begin
    @test occursin(NativeQt.KIT_ARCHIVES, "icu-linux-Rhel8.6-x86_64.7z")
    @test occursin(NativeQt.KIT_ARCHIVES, "qtbase-Linux-RHEL_9_6-GCC-Linux-RHEL_9_6-X86_64.7z")
    @test !occursin(NativeQt.KIT_ARCHIVES, "qtwebengine-Linux.7z")
end

@testset "Native Qt compiler selection remains explicit" begin
    @test_throws ErrorException NativeQt.host_kit(compiler = "unknown")
    if Sys.iswindows()
        kit = NativeQt.host_kit(compiler = "msvc")
        @test kit.directory == "msvc2022_64"
        @test kit.repository_suffix == "_msvc2022_64"
        @test kit.package_suffix == "win64_msvc2022_64"
        @test NativeQt.host_kit().directory == "mingw_64"
    else
        @test !isempty(NativeQt.host_kit().directory)
        @test_throws ErrorException NativeQt.host_kit(compiler = "msvc")
        @test_throws ErrorException NativeQt.host_kit(compiler = "mingw")
    end
    installer = joinpath(@__DIR__, "..", "tools", "install-native-qt.jl")
    @test occursin("--compiler", read(`$(Base.julia_cmd()) --startup-file=no $installer --help`, String))
end

@testset "Installed Studio resolves native installation layouts" begin
    mktempdir() do directory
        @test_throws ErrorException installed_studio_executable(directory)
        for windows in (true, false)
            prefix = joinpath(directory, windows ? "Windows installation" : "Linux installation")
            executable = joinpath(prefix, "bin", windows ? "aimora-studio.exe" : "aimora-studio")
            mkpath(dirname(executable))
            write(executable, "installation path fixture")
            @test installed_studio_executable(prefix; windows) == executable
            @test installed_studio_executable(executable; windows) == executable
        end
        prefix = joinpath(directory, "macOS installation")
        bundle = joinpath(prefix, "aimora-studio.app")
        executable = joinpath(bundle, "Contents", "MacOS", "aimora-studio")
        mkpath(dirname(executable))
        write(executable, "bundle path fixture")
        @test installed_studio_executable(prefix) == executable
        @test installed_studio_executable(bundle) == executable
        @test installed_studio_executable(executable) == executable
    end
end

@testset "Native SDK archive extraction uses the requested directory" begin
    cmake = Sys.which("cmake")
    if isnothing(cmake)
        @test_skip false # Native SDK installation requires CMake.
    else
        mktempdir() do directory
            source = joinpath(directory, "archive source")
            destination = joinpath(directory, "extracted SDK")
            mkpath(source)
            write(joinpath(source, "payload.txt"), "native SDK archive fixture")
            archive = joinpath(directory, "SDK fixture.tar")
            run(Cmd(Cmd([cmake, "-E", "tar", "cf", archive, "payload.txt"]); dir = source))
            NativeQt.extract_archive(cmake, archive, destination)
            @test read(joinpath(destination, "payload.txt"), String) == "native SDK archive fixture"
            @test !isfile(joinpath(directory, "payload.txt"))
        end
    end
end

@testset "Native developer command preserves process streams and exit status" begin
    wrapper = joinpath(@__DIR__, "..", "tools", "native-dev.jl")
    help = read(`$(Base.julia_cmd()) --startup-file=no $wrapper --help`, String)
    @test occursin("native-dev.jl", help)
    @test occursin("--compiler", help)
    kit = get(ENV, "AIMORA_QT_ROOT", joinpath(NativeQt.sdk_root(), NativeQt.locked_version(), NativeQt.host_kit().directory))
    if isfile(joinpath(kit, "lib", "cmake", "Qt6", "Qt6Config.cmake"))
        if Sys.iswindows()
            wrong_compiler = startswith(basename(kit), "msvc") ? "mingw" : "msvc"
            @test_throws ErrorException NativeQt.developer_environment(NativeQt.sdk_root(); qt_root = kit, compiler = wrong_compiler)
        end
        output = IOBuffer()
        diagnostics = IOBuffer()
        child_code = "print(stdout, read(stdin, String)); print(stderr, \"child diagnostic\"); exit(17)"
        command = `$(Base.julia_cmd()) --startup-file=no $wrapper --qt-root $kit -- $(Base.julia_cmd()) --startup-file=no -e $child_code`
        process = run(pipeline(ignorestatus(command); stdin = IOBuffer("child input"), stdout = output, stderr = diagnostics))
        @test process.exitcode == 17
        @test String(take!(output)) == "child input"
        @test String(take!(diagnostics)) == "child diagnostic"
    else
        @test_skip false # Stream forwarding requires a provisioned native Qt kit.
    end
end

@testset "Native SDK receipt publication preserves accepted state" begin
    mktempdir() do directory
        receipt_path = joinpath(directory, "aimora-sdk-receipt.toml")
        original = "qt_version = \"previous\"\n"
        write(receipt_path, original)
        receipt = Dict("qt_version" => NativeQt.locked_version(), "archives" => [])
        @test_throws ErrorException NativeQt.publish_sdk_receipt(receipt_path, receipt) do
            error("Incomplete fixture SDK")
        end
        @test read(receipt_path, String) == original
        @test !ispath(receipt_path * ".partial")
        mkpath(receipt_path * ".partial")
        @test_throws SystemError NativeQt.publish_sdk_receipt(receipt_path, receipt) do
            nothing
        end
        @test read(receipt_path, String) == original
        rm(receipt_path * ".partial")
        validated = Ref(false)
        NativeQt.publish_sdk_receipt(receipt_path, receipt) do
            validated[] = true
        end
        @test validated[]
        @test TOML.parsefile(receipt_path)["qt_version"] == NativeQt.locked_version()
        @test !ispath(receipt_path * ".partial")
    end
end

@testset "Publisher metadata fields remain bounded and explicit" begin
    @test NativeQt.xml_field("<Name>qt.qt6.fixture</Name>", "Name") == "qt.qt6.fixture"
    @test NativeQt.xml_field("<Name><![CDATA[qt.qt6.fixture]]></Name>", "Name") == "qt.qt6.fixture"
    @test NativeQt.xml_field("<Name>Qt &amp; tools</Name>", "Name") == "Qt & tools"
    @test NativeQt.xml_field("<Name>fixture</Name>", "Dependencies") == ""
    @test_throws ErrorException NativeQt.xml_field("<Name>first</Name><Name>second</Name>", "Name")
    package = NativeQt.QtPackage("qt.fixture", "1.0", ["fixture.7z"], String[])
    @test NativeQt.select_package([package], "qt.fixture") === package
    @test_throws ErrorException NativeQt.select_package([package, package], "qt.fixture")
    @test_throws ErrorException NativeQt.select_package([package], "qt.absent")
    @test occursin(r"^6\.\d+\.\d+$", NativeQt.locked_version())
end
