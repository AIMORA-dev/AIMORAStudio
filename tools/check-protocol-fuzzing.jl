# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
function check_protocol_fuzzing(arguments)
    length(arguments) == 1 || error("Usage: julia tools/check-protocol-fuzzing.jl <fuzzer-executable>")
    executable = abspath(only(arguments))
    isfile(executable) || error("Protocol fuzzer executable does not exist: $executable")
    mktempdir() do corpus
        seeds = [
            "{}",
            "[]",
            "{\"id\":\"request\",\"ok\":true,\"result\":{}}",
            "{\"id\":\"request\",\"ok\":false,\"error\":{\"code\":\"invalid\",\"message\":\"rejected\",\"details\":{}}}",
            "{\"ok\":true,\"result\":{},\"error\":{}}",
            "{\"length\":18446744073709551615}",
        ]
        for (index, seed) in enumerate(seeds)
            write(joinpath(corpus, "json-$index"), seed)
        end
        write(joinpath(corpus, "byte-boundaries"), collect(UInt8(0):UInt8(255)))
        artifact_directory = abspath(joinpath(dirname(executable), "fuzz-artifacts"))
        mkpath(artifact_directory)
        artifact_prefix = artifact_directory * (Sys.iswindows() ? "\\" : "/")
        elapsed = @elapsed run(`$executable $corpus -runs=100000 -max_len=1048576 -timeout=10 -seed=20261004 -artifact_prefix=$artifact_prefix`)
        println("Protocol fuzz campaign completed in ", round(elapsed; digits=3), " seconds")
    end
end

check_protocol_fuzzing(ARGS)
