SlopeEngine.exe is the delivered Windows x64 command-line engine for the slope
standard-method check. The binary is intentionally not tracked because this
repository ignores prebuilt *.exe files.

Place the delivered executable at:

    solver/SlopeEngine/SlopeEngine.exe

or configure CMake with:

    -DCAE_SLOPE_ENGINE_EXECUTABLE=<absolute path to SlopeEngine.exe>

To copy the executable into the build runtime's solver/SlopeEngine directory,
run the explicit deployment target:

    cmake --build <build-directory> --target CAE_DEPLOY_SLOPE_ENGINE
