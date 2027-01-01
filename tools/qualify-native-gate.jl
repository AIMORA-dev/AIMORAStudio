# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
using SHA
using TOML

function gate_source_fingerprint(studio, roots)
    entries = Pair{String,String}[]
    for relative in roots
        root = normpath(joinpath(studio, relative))
        isdir(root) || error("Required source root is missing: $root")
        for (directory, _, files) in walkdir(root)
            for file in sort(files)
                path = joinpath(directory, file)
                islink(path) && error("Source fingerprint cannot silently follow a symlink: $path")
                push!(entries, replace(relpath(path, studio), '\\' => '/') => bytes2hex(sha256(read(path))))
            end
        end
    end
    sort!(entries; by = first)
    return bytes2hex(sha256(join(("$(first(entry))=$(last(entry))" for entry in entries), "\n")))
end

function gate_run(command, log_path)
    buffer = IOBuffer()
    elapsed = @elapsed process = run(pipeline(ignorestatus(command), stdout = buffer, stderr = buffer))
    output = String(take!(buffer))
    write(log_path, output)
    success(process) || error("Required command failed; inspect $log_path")
    return output, elapsed
end

function gate_report_cases(xml)
    functions = String[]
    row_records = Dict{String,String}[]
    incidents = 0
    for function_block in eachmatch(r"<TestFunction name=\"([^\"]+)\">(.*?)</TestFunction>"s, xml)
        function_name = String(function_block.captures[1])
        function_name in functions && error("Duplicate test function: $function_name")
        push!(functions, function_name)
        successful = collect(eachmatch(r"<Incident type=\"pass\"[^>]*(?:/>|>.*?</Incident>)"s,
            function_block.captures[2]))
        isempty(successful) && error("No successful terminal incident for $function_name")
        incidents += length(successful)
        for incident in successful
            tag = match(r"<DataTag><!\[CDATA\[(.*?)\]\]></DataTag>"s, incident.match)
            isnothing(tag) && continue
            push!(row_records, Dict("function" => function_name, "row" => String(tag.captures[1])))
        end
    end
    keys = [(row["function"], row["row"]) for row in row_records]
    length(unique(keys)) == length(keys) || error("Duplicate successful parameterized row")
    return (; functions, row_records, incidents)
end

function qualify_native_gate(arguments)
    length(arguments) == 2 || error("Usage: julia tools/qualify-native-gate.jl BUILD_DIRECTORY GATE")
    studio = normpath(joinpath(@__DIR__, ".."))
    build = abspath(arguments[1])
    gate_name = arguments[2]
    manifest = TOML.parsefile(joinpath(studio, "tests", "acceptance-gates.toml"))
    gate = get(manifest["gates"], gate_name, nothing)
    isnothing(gate) && error("Unknown acceptance gate: $gate_name")
    targets = gate["targets"]
    isempty(targets) && error("An empty expected-test manifest cannot pass")
    window_mode = get(gate, "window_mode", "offscreen")
    window_mode in ("offscreen", "native") || error("Unsupported qualification window mode")
    qpa_platform = window_mode == "offscreen" ? "offscreen" :
        Sys.iswindows() ? "windows" : Sys.isapple() ? "cocoa" : get(ENV, "QT_QPA_PLATFORM", "xcb")
    window_mode == "native" && qpa_platform in ("offscreen", "minimal") &&
        error("Native qualification cannot use a headless Qt platform")
    fingerprint = gate_source_fingerprint(studio, gate["source_roots"])
    report_directory = joinpath(build, "acceptance", gate_name, fingerprint)
    ispath(report_directory) && error("This immutable report directory already exists: $report_directory")
    mkpath(report_directory)
    build_targets = String[basename(target["executable"]) for target in targets]
    any(haskey(get(target, "required_environment", Dict()), "AIMORA_MOCK_SERVICE_PATH")
        for target in targets) && push!(build_targets, "aimora_studio_mock_service")
    _, build_seconds = gate_run(`cmake --build $build --target $build_targets --parallel 2`,
        joinpath(report_directory, "build.txt"))
    listing, _ = gate_run(`ctest --test-dir $build -N`, joinpath(report_directory, "registration.txt"))
    registered = Set(m.captures[1] for m in eachmatch(r"Test\s+#\d+:\s+(\S+)", listing))
    expected = [target["ctest"] for target in targets]
    length(unique(expected)) == length(expected) || error("Duplicate expected CTest targets")
    all(name in registered for name in expected) || error("Required CTest targets were not registered")
    service_project = normpath(joinpath(studio, "..", "AIMORAPlatform", "AIMORAService"))
    julia = joinpath(Sys.BINDIR, Sys.iswindows() ? "julia.exe" : "julia")
    any(target["connected"] for target in targets) &&
        (!isfile(julia) || !isfile(joinpath(service_project, "Project.toml"))) &&
        error("Required Julia/service configuration is missing")
    results = Dict{String,Any}[]
    for target in targets
        name = target["ctest"]
        executable = joinpath(build, target["executable"] * (Sys.iswindows() ? ".exe" : ""))
        isfile(executable) || error("Required executable is missing: $executable")
        xml_path = joinpath(report_directory, name * ".xml")
        working_directory = joinpath(build, "tests")
        isdir(working_directory) || error("Required test working directory is missing")
        environment = Dict{String,String}()
        for (key, relative) in get(target, "required_environment", Dict{String,String}())
            value = joinpath(build, relative)
            key == "AIMORA_MOCK_SERVICE_PATH" && Sys.iswindows() && (value *= ".exe")
            ispath(value) || error("Required test capability is missing: $key=$value")
            environment[key] = value
        end
        selected_functions = get(target, "selected_functions", String[])
        all(function_name in get(target, "required_functions", String[]) for function_name in selected_functions) ||
            error("Selected functions must be declared required functions for $name")
        command = addenv(Cmd(`$executable $selected_functions -o $xml_path,xml`; dir = working_directory),
            "QT_QPA_PLATFORM" => qpa_platform, "JULIA_NUM_THREADS" => "1",
            "OPENBLAS_NUM_THREADS" => "1", "AIMORA_NATIVE_JULIA_EXECUTABLE" => julia,
            "AIMORA_NATIVE_SERVICE_PROJECT" => service_project)
        command = addenv(command, environment)
        _, elapsed = gate_run(command, joinpath(report_directory, name * ".log"))
        isfile(xml_path) || error("Required terminal XML report is missing for $name")
        xml = read(xml_path, String)
        occursin("</TestCase>", xml) || error("Truncated test report for $name")
        occursin(r"type=\"(?:skip|fail|xfail|xpass)\"", xml) &&
            error("Mandatory skipped/failed/expected-failure case cannot qualify $name")
        cases = gate_report_cases(xml)
        functions = cases.functions
        lifecycle = count(name -> name in ("initTestCase", "cleanupTestCase"), functions)
        lifecycle == 2 || error("Both initialization and cleanup must execute for $name")
        workflows = filter(name -> !(name in ("initTestCase", "cleanupTestCase")), functions)
        isempty(workflows) && error("No workflow functions executed for $name")
        all(function_name in workflows for function_name in get(target, "required_functions", String[])) ||
            error("Required workflow function did not execute for $name")
        incidents = cases.incidents
        incidents >= length(functions) || error("Missing successful terminal incidents for $name")
        rows = length(cases.row_records)
        row_names = [row["row"] for row in cases.row_records]
        all(row in row_names for row in get(target, "required_rows", String[])) ||
            error("A mandatory parameterized row did not execute for $name")
        push!(results, Dict("ctest_target" => name, "connected" => target["connected"],
            "executable_sha256" => bytes2hex(sha256(read(executable))),
            "required_environment" => environment, "working_directory" => working_directory,
            "workflow_functions" => workflows, "parameterized_rows" => rows,
            "parameterized_row_names" => row_names,
            "parameterized_row_records" => cases.row_records,
            "lifecycle_functions" => lifecycle, "passed_incidents" => incidents,
            "seconds" => elapsed, "xml_sha256" => bytes2hex(sha256(read(xml_path)))))
    end
    gate_source_fingerprint(studio, gate["source_roots"]) == fingerprint ||
        error("Relevant source changed during qualification; evidence cannot be accepted")
    report = Dict("gate" => gate_name, "status" => "passed", "source_fingerprint" => fingerprint,
        "build_seconds" => build_seconds,
        "cmake_cache_sha256" => bytes2hex(sha256(read(joinpath(build, "CMakeCache.txt")))),
        "julia_version" => string(VERSION), "platform" => Sys.MACHINE,
        "backend" => window_mode == "native" ?
            "Qt native $qpa_platform; bounded native tests, not installed acceptance" :
            "Qt offscreen; not OS-native or installed acceptance",
        "window_mode" => window_mode, "qpa_platform" => qpa_platform,
        "limits" => "Sanitizer/toolchain claims require the configured build; ASan does not imply UBSan, leaks or prebuilt Qt instrumentation",
        "targets" => results)
    open(joinpath(report_directory, "report.toml"), "w") do io
        TOML.print(io, report)
    end
    println("QUALIFIED ", gate_name, ": ", length(results), " registered targets; source ", fingerprint)
    println("Report: ", joinpath(report_directory, "report.toml"))
end

if abspath(PROGRAM_FILE) == @__FILE__
    qualify_native_gate(ARGS)
end
