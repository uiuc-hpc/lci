// Copyright (c) 2026 The LCI Project Authors
// SPDX-License-Identifier: NCSA

// Device buffers are freed and reallocated every iteration, so the allocator
// usually returns the same addresses. A registration cached for a freed
// buffer must not be reused for the new one.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "cuda_util.hpp"
#include "lci.hpp"

int main(int argc, char** argv)
{
  size_t msg_size = argc >= 2 ? std::atol(argv[1]) : 65536;
  int niters = argc >= 3 ? std::atoi(argv[2]) : 8;

  lci::g_runtime_init();
  int rank_me = lci::get_rank_me();
  int rank_n = lci::get_rank_n();
  int left = (rank_me - 1 + rank_n) % rank_n;
  int right = (rank_me + 1) % rank_n;

  std::vector<uint8_t> host(msg_size);
  for (int it = 0; it < niters; ++it) {
    void* src = nullptr;
    void* dst = nullptr;
    CUDA_CHECK(cudaMalloc(&src, msg_size));
    CUDA_CHECK(cudaMalloc(&dst, msg_size));
    CUDA_CHECK(cudaMemset(src, (uint8_t)(it * rank_n + rank_me + 1), msg_size));
    CUDA_CHECK(cudaMemset(dst, 0, msg_size));
    CUDA_CHECK(cudaDeviceSynchronize());

    lci::mr_t dst_mr = lci::register_memory(dst, msg_size);
    lci::comp_t sync = lci::alloc_sync_x().threshold(2)();
    lci::status_t st = lci::post_send_x(left, src, msg_size, it, sync)
                           .allow_retry(false)
                           .mr(lci::MR_DEVICE)();
    if (st.is_done()) lci::comp_signal(sync, st);
    st = lci::post_recv_x(right, dst, msg_size, it, sync)
             .allow_retry(false)
             .mr(dst_mr)();
    if (st.is_done()) lci::comp_signal(sync, st);
    lci::sync_wait(sync, nullptr);
    lci::free_comp(&sync);
    lci::deregister_memory(&dst_mr);

    uint8_t expected = (uint8_t)(it * rank_n + right + 1);
    CUDA_CHECK(cudaMemcpy(host.data(), dst, msg_size, cudaMemcpyDeviceToHost));
    for (size_t i = 0; i < msg_size; ++i) {
      if (host[i] != expected) {
        fprintf(stderr,
                "rank %d iter %d: byte %zu is 0x%02x, expected 0x%02x\n",
                rank_me, it, i, host[i], expected);
        exit(EXIT_FAILURE);
      }
    }

    CUDA_CHECK(cudaFree(src));
    CUDA_CHECK(cudaFree(dst));
    lci::barrier();
  }

  lci::g_runtime_fina();
  if (rank_me == 0) printf("Test passed\n");
  return 0;
}
