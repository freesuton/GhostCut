#pragma once
#ifndef ACCELERATE_NEW_LAPACK
#define ACCELERATE_NEW_LAPACK
#endif
#include <Accelerate/Accelerate.h>
#include <onnxruntime_lite_custom_op.h>

// BandIt v2's 16 bidirectional GRUs account for most of the work. Keep the
// original FP32 weights, gate order (z, r, h) and linear_before_reset=1.
// Use Accelerate's matrix kernels for both projections, batching independent
// steps of the input projection. Only the recurrent projection is sequential.
namespace bandit {
using Tensor = Ort::Custom::Tensor<float>;
inline void gru(const Tensor& x,const Tensor& w,const Tensor& r,const Tensor& bias,Tensor& output) {
    constexpr int H=256, I=128, G=3*H;
    using Shape=std::vector<int64_t>;
    const auto& shape=x.Shape();
    if (shape.size()!=3 || shape[2]!=I || shape[0]<1 || shape[0]>1024 || shape[1]<1 || shape[1]>1024 ||
        w.Shape()!=Shape{2,G,I} || r.Shape()!=Shape{2,G,H} || bias.Shape()!=Shape{2,2*G})
        throw std::runtime_error("Unexpected BandIt GRU dimensions");
    const int steps=int(shape[0]), batch=int(shape[1]), count=batch*H;
    float* y=output.Allocate({steps,2,batch,H});
    const int block=std::max(1,4096/batch);
    std::vector<float> projection(block*batch*G), hidden(batch*G), gates(2*count), candidate(count), zero(count);
    for(int dir=0;dir<2;++dir) {
        const float* b=bias.Data()+dir*2*G;
        const float* prev=zero.data();
        for(int t=0;t<steps;t+=block) {
            const int n=std::min(block,steps-t), first=dir?steps-t-n:t;
            cblas_sgemm(CblasRowMajor,CblasNoTrans,CblasTrans,n*batch,G,I,1,
                x.Data()+first*batch*I,I,w.Data()+dir*G*I,I,0,projection.data(),G);
            for(int j=0;j<n;++j) {
                const int k=dir?n-1-j:j;
                const float* p=projection.data()+k*batch*G;
                float* next=y+((first+k)*2+dir)*count;
                cblas_sgemm(CblasRowMajor,CblasNoTrans,CblasTrans,batch,G,H,1,
                    prev,H,r.Data()+dir*G*H,H,0,hidden.data(),G);
                // sigmoid(x) = (tanh(x/2)+1)/2
                for(int row=0;row<batch;++row)
                    for(int h=0;h<2*H;++h)
                        gates[row*2*H+h]=.5f*(p[row*G+h]+b[h]+hidden[row*G+h]+b[G+h]);
                const int twice=2*count;
                vvtanhf(gates.data(),gates.data(),&twice);
                for(int row=0;row<batch;++row)
                    for(int h=0;h<H;++h) {
                        const int a=2*H+h;
                        const float reset=.5f*(1+gates[row*2*H+H+h]);
                        candidate[row*H+h]=p[row*G+a]+b[a]+reset*(hidden[row*G+a]+b[G+a]);
                    }
                vvtanhf(candidate.data(),candidate.data(),&count);
                for(int row=0;row<batch;++row)
                    for(int h=0;h<H;++h) {
                        int i=row*H+h;
                        const float z=.5f*(1+gates[row*2*H+h]);
                        next[i]=(1-z)*candidate[i]+z*prev[i];
                    }
                prev=next;
            }
        }
    }
}
}
