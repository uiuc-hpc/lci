// Copyright (c) 2026 The LCI Project Authors
// SPDX-License-Identifier: NCSA

#include <cstdlib>
#include <csignal>
#include <cstring>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#if LCI_USE_REG_CACHE

static void reg_cache_test_signal_handler(int) {}

// The registration cache initializes the bundled UCS library, which must not
// take over the application's signal handlers.
TEST(RegCache, keeps_application_signal_handlers)
{
  const int signals[] = {SIGHUP, SIGILL, SIGBUS, SIGFPE, SIGSEGV};
  constexpr size_t n = sizeof(signals) / sizeof(signals[0]);
  struct sigaction ours = {}, saved[n];
  ours.sa_handler = reg_cache_test_signal_handler;
  for (size_t i = 0; i < n; ++i) {
    ASSERT_EQ(sigaction(signals[i], &ours, &saved[i]), 0);
  }

  lci::g_runtime_init();
  lci::device_impl_t* device = lci::get_default_device().get_impl();
  const bool cache_valid =
      device->rcache_handle && device->rcache_handle->is_valid();
  for (size_t i = 0; i < n; ++i) {
    struct sigaction current;
    ASSERT_EQ(sigaction(signals[i], nullptr, &current), 0);
    EXPECT_EQ(current.sa_handler, reg_cache_test_signal_handler)
        << "signal " << signals[i];
  }
  lci::g_runtime_fina();

  for (size_t i = 0; i < n; ++i) {
    sigaction(signals[i], &saved[i], nullptr);
  }
  if (!cache_valid) {
    GTEST_SKIP() << "UCX registration cache not available";
  }
}

TEST(RegCache, rmr_preserves_user_base_for_subrange)
{
  lci::g_runtime_init();

  const size_t page_size = static_cast<size_t>(sysconf(_SC_PAGESIZE));
  ASSERT_GT(page_size, 0u);

  void* allocation = nullptr;
  ASSERT_EQ(posix_memalign(&allocation, page_size, page_size * 4), 0);
  ASSERT_NE(allocation, nullptr);

  char* user_base = static_cast<char*>(allocation) + 848;
  constexpr size_t user_size = 8117;

  lci::mr_t mr = lci::register_memory(user_base, user_size);
  lci::rmr_t rmr = lci::get_rmr(mr);

  EXPECT_EQ(rmr.base, reinterpret_cast<uintptr_t>(user_base));
  EXPECT_LE(rmr.mr_base, rmr.base);

  lci::deregister_memory(&mr);
  free(allocation);
  lci::g_runtime_fina();
}

// A request that overlaps a cached region is registered as their union. If
// part of the cached region has been unmapped and the cache has not seen the
// unmap event yet (a queued event in practice; here a munmap through the raw
// syscall, which the memory hooks do not intercept), registering the union
// fails. The cache must then register the requested range alone.
TEST(RegCache, merged_region_with_unmapped_part)
{
  lci::g_runtime_init();
  lci::device_impl_t* device = lci::get_default_device().get_impl();
  if (!device->rcache_handle || !device->rcache_handle->is_valid()) {
    lci::g_runtime_fina();
    GTEST_SKIP() << "UCX registration cache not available";
  }

  const size_t mb = 1 << 20;
  char* base = static_cast<char*>(mmap(nullptr, 9 * mb, PROT_READ | PROT_WRITE,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  ASSERT_NE(base, MAP_FAILED);
  memset(base, 1, 9 * mb);

  // Cache [base + 1 MB, base + 9 MB); it stays cached after deregistration.
  lci::mr_t cached = lci::register_memory(base + mb, 8 * mb);
  lci::deregister_memory(&cached);
  // Unmap the tail of the cached region behind the cache's back.
  ASSERT_EQ(syscall(SYS_munmap, base + 5 * mb, 4 * mb), 0);

  // Overlaps the cached region: the merged range reaches the unmapped tail.
  lci::mr_t mr = lci::register_memory(base, 2 * mb);
  lci::rmr_t rmr = lci::get_rmr(mr);
  EXPECT_EQ(rmr.base, reinterpret_cast<uintptr_t>(base));
  EXPECT_LE(rmr.mr_base, rmr.base);

  lci::deregister_memory(&mr);
  munmap(base, 5 * mb);
  lci::g_runtime_fina();
}

#endif  // LCI_USE_REG_CACHE
