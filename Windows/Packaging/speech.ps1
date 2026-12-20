# The build host fetches the engine and weights. The installed editor uses local files only.
param([Parameter(Mandatory)][string]$Directory)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $Directory -Force | Out-Null
function Get-VerifiedSpeechFile([string]$Name, [string]$Url, [string]$Sha) {
    $dest = Join-Path $Directory $Name
    if (!(Test-Path -LiteralPath $dest)) {
        $part = "$dest.partial"
        Invoke-WebRequest -Uri $Url -OutFile $part
        if ((Get-FileHash $part).Hash -ne $Sha) { throw "Checksum mismatch for $Name" }
        Move-Item -LiteralPath $part -Destination $dest
    }
    if ((Get-FileHash $dest).Hash -ne $Sha) { throw "Checksum mismatch for $Name" }
}
Get-VerifiedSpeechFile 'whisper.tar.gz' 'https://codeload.github.com/ggml-org/whisper.cpp/tar.gz/refs/tags/v1.7.6' '166140e9a6d8a36f787a2bd77f8f44dd64874f12dd8359ff7c1f4f9acb86202e'
Get-VerifiedSpeechFile 'speech.bin' 'https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base-q5_1.bin' '422f1ae452ade6f30a004d7e5c6a43195e4433bc370bf23fac9cc591f01a8898'
Get-VerifiedSpeechFile 'Whisper-LICENSE.txt' 'https://raw.githubusercontent.com/openai/whisper/v20250625/LICENSE' 'b5d65a59060e68c4ff940e1eddfa6f94b2d68fdf58ed7f4dd57721c997e35e9d'

tar.exe -xf "$Directory/whisper.tar.gz" -C $Directory
if ($LASTEXITCODE) { throw 'whisper.cpp extraction failed' }
$src = "$Directory/whisper.cpp-1.7.6"
# Include the standard algorithms explicitly for toolchains without transitive headers.
$common = "$src/examples/common.cpp"
[IO.File]::WriteAllText($common,"#include <algorithm>"+[Environment]::NewLine+[IO.File]::ReadAllText($common))
$flags = @(
    '-DCMAKE_BUILD_TYPE=Release','-DBUILD_SHARED_LIBS=OFF','-DGGML_NATIVE=OFF',
    '-DGGML_AVX=OFF','-DGGML_AVX2=OFF','-DGGML_FMA=OFF','-DGGML_F16C=OFF',
    '-DGGML_BMI2=OFF','-DGGML_OPENMP=OFF','-DGGML_METAL=OFF',
    '-DWHISPER_BUILD_TESTS=OFF','-DWHISPER_BUILD_SERVER=OFF'
)
cmake -S $src -B "$Directory/win" -G Ninja @flags
if ($LASTEXITCODE) { throw 'whisper.cpp configure failed' }
cmake --build "$Directory/win" --target whisper-cli --parallel 4
if ($LASTEXITCODE) { throw 'whisper.cpp build failed' }
