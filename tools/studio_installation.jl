# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0

function installed_studio_executable(target::AbstractString; windows::Bool = Sys.iswindows())
    location = abspath(target)
    if isfile(location)
        return location
    end
    candidates = (
        joinpath(location, "Contents", "MacOS", "aimora-studio"),
        joinpath(location, "aimora-studio.app", "Contents", "MacOS", "aimora-studio"),
        joinpath(location, "bin", windows ? "aimora-studio.exe" : "aimora-studio"),
    )
    for executable in candidates
        isfile(executable) && return executable
    end
    error("Installed Studio executable does not exist under: $location")
end
