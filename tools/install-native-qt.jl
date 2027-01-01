# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
include(joinpath(@__DIR__, "native_qt.jl"))

function install_native_qt(arguments)
    if arguments == ["--help"]
        println("julia tools/install-native-qt.jl [--sdk-root DIRECTORY] [--compiler default|mingw|msvc]")
        return 0
    end
    root = NativeQt.sdk_root()
    compiler = get(ENV, "AIMORA_QT_COMPILER", "default")
    index = 1
    while index <= length(arguments)
        option = arguments[index]
        index < length(arguments) || error("Missing value for $option.")
        if option == "--sdk-root"
            root = arguments[index + 1]
        elseif option == "--compiler"
            compiler = arguments[index + 1]
        else
            error("Unknown option $option. Use --help.")
        end
        index += 2
    end
    NativeQt.install_sdk(root; compiler)
    return 0
end

exit(try
    install_native_qt(ARGS)
catch exception
    NativeQt.cli_error(exception)
end)
