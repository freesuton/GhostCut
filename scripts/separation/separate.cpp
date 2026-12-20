// GhostCut offline worker. One process owns one session; clipping, cancellation
// and publishing completed files are handled by the editor.
#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"
#include <onnxruntime_cxx_api.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <complex>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

#ifdef __APPLE__
#include "accelerate_gru.h"
#endif

namespace {
using Path = std::filesystem::path;
using Samples = std::vector<float>;
using Stems = std::array<Samples, 2>;
using Complex = std::complex<float>;
constexpr int N = 2048, hop = 512, bins = N/2 + 1, rate = 48000;
constexpr double pi = 3.141592653589793;
// Retain a full second of two-sided context at joins without processing
// every interior second twice. Both stems use the same raised-cosine fade.
constexpr int chunk = 8 * rate, overlap = rate, stride = chunk - overlap;

class Wave {
    drwav stream{};
public:
    explicit Wave(const Path& path, unsigned channels = 0) {
        drwav_data_format format{drwav_container_riff, DR_WAVE_FORMAT_IEEE_FLOAT, channels, rate, 32};
#ifdef _WIN32
        bool ok = channels ? drwav_init_file_write_w(&stream, path.c_str(), &format, nullptr)
                           : drwav_init_file_w(&stream, path.c_str(), nullptr);
#else
        bool ok = channels ? drwav_init_file_write(&stream, path.c_str(), &format, nullptr)
                           : drwav_init_file(&stream, path.c_str(), nullptr);
#endif
        if (!ok) throw std::runtime_error("Cannot open WAV file.");
    }
    Wave(const Wave&) = delete;
    ~Wave() { drwav_uninit(&stream); }
    unsigned channels() const { return stream.channels; }
    int frames() const {
        if (stream.sampleRate != rate || !channels() || channels() > 2 || !stream.totalPCMFrameCount ||
            stream.totalPCMFrameCount > (0xffffffffu-128)/(channels()*4))
            throw std::runtime_error("Expected a nonempty 48 kHz mono or stereo recording under the WAV size limit.");
        return static_cast<int>(stream.totalPCMFrameCount);
    }
    Samples read(int at, unsigned n) {
        Samples samples(n * channels());
        if (!drwav_seek_to_pcm_frame(&stream, at) ||
            drwav_read_pcm_frames_f32(&stream, n, samples.data()) != n)
            throw std::runtime_error("Incomplete input audio.");
        return samples;
    }
    void write(const Samples& samples, unsigned n) {
        if (drwav_write_pcm_frames(&stream, n, samples.data()) != n)
            throw std::runtime_error("Cannot save separated audio. Check free space.");
    }
};

// Centered STFT and weighted overlap-add inverse, matching the training
// spectrogram's periodic Hann window, reflection and window-energy scaling.
class Spectral {
    std::array<Complex, N/2> roots;
    std::array<float, N> window;
    float scale;
    void fft(std::array<Complex,N>& x, bool inverse) const {
        for (int i=1, j=0; i<N; ++i) {
            int bit = N/2;
            while (j & bit) { j ^= bit; bit >>= 1; }
            j ^= bit;
            if (i < j) std::swap(x[i], x[j]);
        }
        for (int half=1; half<N; half*=2) {
            for (int i=0; i<N; i+=2*half) {
                for (int j=0; j<half; ++j) {
                    auto w = roots[j * (N / (2*half))];
                    auto v = x[i+j+half] * (inverse ? std::conj(w) : w);
                    x[i+j+half] = x[i+j] - v;
                    x[i+j] += v;
                }
            }
        }
    }
public:
    Spectral() {
        for (int i=0; i<N/2; ++i) roots[i] = std::polar(1.f, float(-2*pi*i/N));
        for (int i=0; i<N; ++i) window[i] = float(0.5 - 0.5*std::cos(2*pi*i/N));
        scale = std::sqrt(0.375f*N);
    }
    Stems split(Ort::Session& session, const Samples& signal) const {
        int n = static_cast<int>(signal.size());
        int frames = n/hop+1;
        Samples input(frames * 2*bins);
        std::array<Complex,N> x;
        for (int t=0; t<frames; ++t) {
            for (int i=0; i<N; ++i) {
                int index = std::abs(t*hop+i-N/2);
                if (index >= n) index = 2*n-2-index;
                x[i] = signal[index] * window[i];
            }
            fft(x,false);
            for (int k=0; k<bins; ++k) {
                auto z = x[k] / scale;
                input[2*(t*bins+k)] = z.real();
                input[2*(t*bins+k)+1] = z.imag();
            }
        }
        auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        int64_t shape[] = {frames, 2*bins};
        auto tensor = Ort::Value::CreateTensor<float>(memory,input.data(),input.size(),shape,2);
        const char* inputs[] = {"spectrum"};
        const char* outputs[] = {"voice","background"};
        auto masks = session.Run(Ort::RunOptions{nullptr}, inputs,&tensor,1,outputs,2);
        Stems result{Samples(n), Samples(n)};
        Samples weights(n);
        for (int s=0; s<2; ++s) {
            if (masks[s].GetTensorTypeAndShapeInfo().GetElementCount() != input.size())
                throw std::runtime_error("Unexpected BandIt output.");
            auto mask = masks[s].GetTensorData<float>();
            for (int t=0; t<frames; ++t) {
                for (int k=0; k<bins; ++k) {
                    int j = 2*(t*bins+k);
                    x[k] = Complex(input[j],input[j+1]) * Complex(mask[j],mask[j+1]);
                    if (k>0 && k<N/2) x[N-k] = std::conj(x[k]);
                }
                fft(x,true);
                for (int i=0; i<N; ++i) {
                    int j = t*hop+i-N/2;
                    if (j<0 || j>=n) continue;
                    if (s==0) weights[j] += window[i]*window[i];
                    result[s][j] += x[i].real()*window[i]*(scale/N);
                }
            }
            for (int j=0; j<n; ++j) {
                result[s][j] /= weights[j];
                if (!std::isfinite(result[s][j])) throw std::runtime_error("Invalid output sample.");
            }
        }
        return result;
    }
};

void separate(const Path& model, const Path& input, const Path& voice, const Path& background) {
    if (std::filesystem::exists(voice) || std::filesystem::exists(background) || voice==background)
        throw std::runtime_error("Choose two new output files.");
    Wave source(input);
    int total = source.frames(), channels = source.channels();
#ifdef __APPLE__
    // Thousands of small recurrent GEMMs. Splitting each across a thread
    // pool costs more than the multiplication. Confined to this helper.
    setenv("VECLIB_MAXIMUM_THREADS", "1", 1);
#endif
    Ort::Env env(ORT_LOGGING_LEVEL_ERROR,"GhostCut");
#ifdef __APPLE__
    std::unique_ptr<Ort::Custom::OrtLiteCustomOp> gru{Ort::Custom::CreateLiteCustomOp("BandItGRU","CPUExecutionProvider",bandit::gru)};
    Ort::CustomOpDomain domain("com.ghostcut");
    domain.Add(gru.get());
#endif
    Ort::SessionOptions options;
#ifdef __APPLE__
    options.Add(domain);
#endif
    options.SetIntraOpNumThreads(4);
    options.SetInterOpNumThreads(1);
    options.DisableCpuMemArena();
    options.DisableMemPattern();
    Ort::Session session(env,model.c_str(),options);
    Spectral spectral;
    Wave speech(voice,channels), rest(background,channels);
    Stems pending{Samples(overlap*channels),Samples(overlap*channels)};
    for (int start=0; start<total; start+=stride) {
        int n = std::min(chunk,total-start);
        auto in = source.read(start,n);
        bool last = start+n==total;
        int emit = last ? n : stride;
        Stems out{Samples(emit*channels), Samples(emit*channels)};
        bool identical = channels==2;
        for (int i=0; identical && i<n; ++i) identical = in[2*i]==in[2*i+1];
        Stems stems;
        for (int c=0; c<channels; ++c) {
            if (c==0 || !identical) {
                Samples mono(std::max(n, rate));
                for (int i=0; i<n; ++i) mono[i]=in[i*channels+c];
                if (std::all_of(mono.begin(),mono.end(),[](float value){return value==0;}))
                    stems = {Samples(n), Samples(n)};
                else
                    stems = spectral.split(session, mono);
            }
            for (int i=0; i<n; ++i) {
                int j = i*channels+c;
                float fade = (start && i<overlap) ? float(0.5-0.5*std::cos(pi*i/overlap)) : 1.f;
                for (int s=0; s<2; ++s) {
                    if (i>=emit) pending[s][j-emit*channels]=stems[s][i];
                    else if (start && i<overlap) out[s][j] = fade*stems[s][i]+(1-fade)*pending[s][j];
                    else out[s][j] = stems[s][i];
                }
            }
            std::cout << (start+double(emit)*(c+1)/channels)/total << std::endl;
        }
        speech.write(out[0],emit);
        rest.write(out[1],emit);
        if (last) break;
    }
}
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        if (argc != 5) throw std::runtime_error("Usage: gc-separate model.onnx input.wav voice.wav background.wav");
        separate(argv[1],argv[2],argv[3],argv[4]);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
