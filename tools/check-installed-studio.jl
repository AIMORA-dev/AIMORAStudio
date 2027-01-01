# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
include(joinpath(@__DIR__, "studio_installation.jl"))

function check_installed_studio(arguments)
    if arguments == ["--help"]
        println("Usage: julia tools/check-installed-studio.jl <installation-directory-or-executable> [--service-project DIRECTORY]")
        return 0
    end
    length(arguments) in (1, 3) || error("Provide an installation and optional --service-project DIRECTORY")
    length(arguments) == 3 && arguments[2] != "--service-project" &&
        error("Unknown installation-check option: $(arguments[2])")
    executable = installed_studio_executable(first(arguments))
    isfile(executable) || error("Installed Studio executable does not exist: $executable")
    environment = Dict{String,String}(ENV)
    for key in ("QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "Qt6_ROOT", "AIMORA_QT_ROOT",
                "CMAKE_PREFIX_PATH", "LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH", "DYLD_FRAMEWORK_PATH")
        pop!(environment, key, nothing)
    end
    environment["PATH"] = if Sys.iswindows()
        system_root = get(environment, "SystemRoot", get(environment, "SYSTEMROOT", "C:\\Windows"))
        join((joinpath(system_root, "System32"), system_root), ';')
    else
        "/usr/bin:/bin:/usr/sbin:/sbin"
    end
    environment["QT_SCALE_FACTOR"] = "2"
    function check_terminal_report(arguments, expected_report)
        output = IOBuffer()
        try
            run(pipeline(setenv(Cmd(arguments), environment); stdout=output, stderr=output))
        catch
            print(stderr, String(take!(output)))
            rethrow()
        end
        report = String(take!(output))
        print(report)
        occursin(expected_report, report) || error("Missing required terminal report: $expected_report")
    end
    for theme in ("light", "dark")
        started = time_ns()
        check_terminal_report([executable, "--shell-smoke", "--theme=$theme"],
                              "AIMORAStudio native shell smoke passed.")
        println("Installed Studio $theme smoke passed without SDK search paths in ",
                round((time_ns() - started) / 1.0e9; digits = 3), " seconds")
    end
    if length(arguments) == 3
        service_project = abspath(arguments[3])
        entrypoint = joinpath(service_project, "bin", "aimora-service.jl")
        isfile(joinpath(service_project, "Project.toml")) && isfile(entrypoint) ||
            error("Service project/entrypoint is missing: $service_project")
        julia = joinpath(Sys.BINDIR, Sys.iswindows() ? "julia.exe" : "julia")
        isfile(julia) || error("Julia executable is missing: $julia")
        mktempdir() do allowed_root
            started = time_ns()
            check_terminal_report(
                [executable, "--service-smoke", "--service-program=$julia",
                 "--service-argument=--startup-file=no", "--service-argument=--threads=1",
                 "--service-argument=--project=$service_project",
                 "--service-argument=$entrypoint", "--service-root=$allowed_root"],
                "AIMORAService authenticated smoke passed")
            println("Installed Studio explicit Julia service check passed in ",
                    round((time_ns() - started) / 1.0e9; digits=3), " seconds")
        end
    end
    return 0
end

exit(try
    check_installed_studio(ARGS)
catch exception
    print(stderr, "Installed Studio check: ")
    if exception isa ProcessFailedException
        println(stderr, "installed executable failed; inspect its preceding diagnostics")
    else
        showerror(stderr, exception)
        println(stderr)
    end
    1
end)
