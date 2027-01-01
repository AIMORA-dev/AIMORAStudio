# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
include(joinpath(@__DIR__, "native_qt.jl"))

function run_native_development(arguments)
    if arguments == ["--help"]
        println("julia tools/native-dev.jl [--sdk-root DIRECTORY] [--qt-root KIT] [--compiler default|mingw|msvc] -- COMMAND [ARGUMENTS...]")
        return 0
    end
    root = NativeQt.sdk_root()
    qt_root = get(ENV, "AIMORA_QT_ROOT", "")
    compiler = get(ENV, "AIMORA_QT_COMPILER", "default")
    index = 1
    while index <= length(arguments) && arguments[index] != "--"
        option = arguments[index]
        index < length(arguments) || error("Missing value for $option.")
        if option == "--sdk-root"
            root = arguments[index + 1]
        elseif option == "--qt-root"
            qt_root = arguments[index + 1]
        elseif option == "--compiler"
            compiler = arguments[index + 1]
        else
            error("Unknown option $option. Use --help.")
        end
        index += 2
    end
    index < length(arguments) || error("Supply -- followed by a native command.")
    environment = NativeQt.developer_environment(root; qt_root, compiler)
    command = setenv(Cmd(arguments[(index + 1):end]), environment)
    process = run(pipeline(command; stdin = stdin, stdout = stdout, stderr = stderr); wait = false)
    wait(process)
    code = Int(process.exitcode)
    # Preserve unsigned Windows NTSTATUS bits through Julia's signed exit argument.
    return Sys.iswindows() && code > typemax(Int32) ? code - (Int64(1) << 32) : code
end

exit(try
    run_native_development(ARGS)
catch exception
    NativeQt.cli_error(exception)
end)
