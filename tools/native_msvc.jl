# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0

function msvc_environment(inherited::Dict{String, String})
    Sys.iswindows() || error("MSVC development is available only on Windows.")
    environment = Dict{String, String}(uppercase(key) => value for (key, value) in inherited)
    program_files = get(environment, "PROGRAMFILES(X86)", "C:\\Program Files (x86)")
    discovery = joinpath(program_files, "Microsoft Visual Studio", "Installer", "vswhere.exe")
    isfile(discovery) || error("Install Visual Studio BuildTools with the C++ workload before selecting MSVC.")
    installation = strip(read(setenv(Cmd([discovery, "-latest", "-products", "*", "-requires",
        "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"]), environment), String))
    isempty(installation) && error("No Visual C++ x64 toolchain was found.")
    batch = joinpath(installation, "Common7", "Tools", "VsDevCmd.bat")
    isfile(batch) || error("Visual Studio's developer environment entrypoint is missing.")
    shell = get(environment, "COMSPEC", joinpath(get(environment, "SYSTEMROOT", "C:\\Windows"), "System32", "cmd.exe"))
    output = read(setenv(Cmd([shell, "/d", "/c", "call", batch, "-no_logo", "-arch=x64",
        "-host_arch=x64", ">", "nul", "&&", "set"]), environment), String)
    for line in split(output, '\n')
        line = strip(line, '\r')
        (startswith(line, "=") || !contains(line, '=')) && continue
        key, value = split(line, '='; limit = 2)
        environment[uppercase(key)] = value
    end
    tools = get(environment, "VCTOOLSINSTALLDIR", "")
    compiler = joinpath(tools, "bin", "Hostx64", "x64", "cl.exe")
    isfile(compiler) || error("Visual Studio did not provide its x64 C++ compiler.")
    environment["CC"] = compiler
    environment["CXX"] = compiler
    return environment
end
