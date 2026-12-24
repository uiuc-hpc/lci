// Copyright (c) 2025-2026 The LCI Project Authors
// SPDX-License-Identifier: NCSA

#include "lci_internal.hpp"

namespace lci
{
namespace
{
char* dup_string_or_null(const std::string& value)
{
  if (value.empty()) {
    return nullptr;
  }
  char* ret = static_cast<char*>(malloc(value.size() + 1));
  strcpy(ret, value.c_str());
  return ret;
}

bool matches_device_name(struct fi_info* ofi_info,
                         const std::string& requested_device_name)
{
  if (requested_device_name.empty()) {
    return true;
  }
  return ofi_info->domain_attr != nullptr &&
         ofi_info->domain_attr->name != nullptr &&
         requested_device_name == ofi_info->domain_attr->name;
}

struct fi_info* select_info(struct fi_info* ofi_info,
                            const std::string& requested_device_name)
{
  struct fi_info* first_match = nullptr;
  struct fi_info* cxi_match = nullptr;

  for (struct fi_info* cur = ofi_info; cur; cur = cur->next) {
    if (!matches_device_name(cur, requested_device_name)) {
      continue;
    }
    if (first_match == nullptr) {
      first_match = cur;
    }
    if (strcmp(cur->fabric_attr->prov_name, "cxi") == 0) {
      cxi_match = cur;
      break;
    }
  }

  if (cxi_match != nullptr) {
    return cxi_match;
  }
  return first_match;
}
}  // namespace

bool ofi_net_context_impl_t::check_availability()
{
  struct fi_info* ofi_info;
  int ret =
      fi_getinfo(FI_VERSION(1, 6), nullptr, nullptr, 0, nullptr, &ofi_info);
  if (ret) {
    return false;
  }
  fi_freeinfo(ofi_info);
  return true;
}

ofi_net_context_impl_t::ofi_net_context_impl_t(runtime_t runtime_, attr_t attr_)
    : net_context_impl_t(runtime_, attr_)
{
  uint32_t v = fi_version();
  int major = FI_MAJOR(v);
  int minor = FI_MINOR(v);
  // cxi accepts FI_REMOTE_CQ_DATA on fi_writemsg since libfabric 2.7.
  const char* cxi_enable_writedata = getenv("FI_CXI_ENABLE_WRITEDATA");
  bool cxi_writedata_requested = attr.ofi_provider_name == "cxi" &&
                                 cxi_enable_writedata != nullptr &&
                                 strcmp(cxi_enable_writedata, "1") == 0 &&
                                 (major > 2 || (major == 2 && minor >= 7));
  char* prov_name_hint = dup_string_or_null(attr.ofi_provider_name);
  char* device_name_hint = dup_string_or_null(attr.device_name);
  struct fi_info* hints;
  hints = fi_allocinfo();
  hints->fabric_attr->prov_name = prov_name_hint;
  hints->domain_attr->name = device_name_hint;
  hints->ep_attr->type = FI_EP_RDM;
  // not available on all clusters that we have access to.
  // hints->ep_attr->protocol = FI_PROTO_CXI_RNR;
  hints->domain_attr->mr_mode = FI_MR_VIRT_ADDR | FI_MR_ALLOCATED |
                                FI_MR_PROV_KEY | FI_MR_LOCAL | FI_MR_ENDPOINT;
  hints->domain_attr->threading = FI_THREAD_SAFE;
  hints->domain_attr->control_progress = FI_PROGRESS_MANUAL;
  hints->domain_attr->data_progress = FI_PROGRESS_MANUAL;
  hints->domain_attr->threading = FI_THREAD_SAFE;
  // Injection is optional. Use the provider's advertised limit below instead
  // of filtering out providers that do not support it.
  hints->caps = FI_RMA | FI_MSG;
  // Providers like native psm2 require FI_CONTEXT; see ofi_detail::op_ctx_t.
  hints->mode = FI_CONTEXT;
  // LCI needs at least the 32-bit immediate in the CQ data. psm2 lists a
  // variant without CQ data (its 64-bit tag layout) first; skip it.
  hints->domain_attr->cq_data_size = sizeof(net_imm_data_t);

  // Create ofi_info.
  struct fi_info* all_infos;
  int ret =
      fi_getinfo(FI_VERSION(1, 6), nullptr, nullptr, 0, hints, &all_infos);
  if (ret) {
    int err = ret < 0 ? -ret : ret;
#if defined(LCI_USE_CUDA) || defined(LCI_USE_HIP)
    const char* hint =
        " [GPU builds require an OFI provider with FI_HMEM; on a network "
        "without GPU support, build LCI with LCI_USE_CUDA=OFF / "
        "LCI_USE_HIP=OFF]";
#else
    const char* hint = "";
#endif  // LCI_USE_CUDA || LCI_USE_HIP
    if (!attr.device_name.empty()) {
      LCI_Assert(false, "Cannot find OFI device/domain %s: %s%s\n",
                 attr.device_name.c_str(), fi_strerror(err), hint);
    } else {
      LCI_Assert(false, "err : %s (%s:%d)%s\n", fi_strerror(err), __FILE__,
                 __LINE__, hint);
    }
  }
  // According to the libfabric documentation, fi_getinfo call should
  // return the endpoints that are highest performing first.
  // But it appears cxi provider doesn't follow this rule,
  // so we have to do the search ourselves.
  struct fi_info* selected_info = select_info(all_infos, attr.device_name);
  if (selected_info == nullptr) {
    LCI_Assert(false, "Cannot find OFI device/domain %s\n",
               attr.device_name.c_str());
  }
  ofi_info = fi_dupinfo(selected_info);
  fi_freeinfo(all_infos);
  // Ask the selected provider, domain, and protocol again with extra
  // capabilities. On failure, keep the current ofi_info.
  auto requery = [&](uint64_t extra_caps) {
    free(hints->fabric_attr->prov_name);
    hints->fabric_attr->prov_name = strdup(ofi_info->fabric_attr->prov_name);
    free(hints->domain_attr->name);
    hints->domain_attr->name = ofi_info->domain_attr->name
                                   ? strdup(ofi_info->domain_attr->name)
                                   : nullptr;
    hints->ep_attr->protocol = ofi_info->ep_attr->protocol;
    hints->caps |= extra_caps;
    int rc =
        fi_getinfo(FI_VERSION(1, 6), nullptr, nullptr, 0, hints, &all_infos);
    if (rc != 0) {
      hints->caps &= ~extra_caps;
      return rc;
    }
    fi_freeinfo(ofi_info);
    ofi_info = fi_dupinfo(all_infos);
    fi_freeinfo(all_infos);
    return 0;
  };
#if defined(LCI_USE_CUDA) || defined(LCI_USE_HIP)
#ifndef FI_HMEM
#error "The current libfabric version does not have GPU support"
#endif  // FI_HMEM
  // Whether device memory can be registered is a property of the provider
  // chosen above, not a criterion for choosing one. Asking for FI_HMEM in the
  // first query narrows the list to providers that support it: where only shm
  // does (an AWS g4dn without EFA), LCI would pick shm and never reach another
  // node. FI_HMEM needs FI_MR_HMEM in mr_mode as well.
  hints->domain_attr->mr_mode |= FI_MR_HMEM;
  ret = requery(FI_HMEM);
  can_register_device_memory = ret == 0;
  if (!can_register_device_memory) {
    hints->domain_attr->mr_mode &= ~FI_MR_HMEM;
    LCI_Log(LOG_INFO, "ofi",
            "Provider %s cannot register device memory (%s); registering a "
            "device buffer will fail\n",
            ofi_info->fabric_attr->prov_name, fi_strerror(-ret));
  }
#endif  // LCI_USE_CUDA || LCI_USE_HIP
  attr.support_fetch_add = requery(FI_ATOMIC) == 0;
  // The CQ data carries the sender's rank in its upper 32 bits. With less
  // than 8 bytes (psm2 has 4), take the rank from FI_SOURCE instead: ask the
  // same provider and domain again with FI_SOURCE added.
  rank_from_src = ofi_info->domain_attr->cq_data_size < sizeof(uint64_t);
  if (rank_from_src && !(ofi_info->caps & FI_SOURCE)) {
    ret = requery(FI_SOURCE);
    LCI_Assert(ret == 0,
               "Provider %s has %zu bytes of CQ data and no FI_SOURCE: %s\n",
               ofi_info->fabric_attr->prov_name,
               ofi_info->domain_attr->cq_data_size, fi_strerror(-ret));
  }
  use_op_ctx = (ofi_info->mode & FI_CONTEXT) != 0;
  LCI_Log(LOG_STATUS, "ofi", "Domain name: %s\n",
          ofi_info->domain_attr && ofi_info->domain_attr->name
              ? ofi_info->domain_attr->name
              : "(unknown)");
  LCI_Log(LOG_STATUS, "ofi", "Provider name: %s\n",
          ofi_info->fabric_attr->prov_name);
  LCI_Log(LOG_INFO, "ofi", "Protocol: %s\n",
          fi_tostr(&(ofi_info->ep_attr->protocol), FI_TYPE_PROTOCOL));
  LCI_Log(LOG_INFO, "ofi", "MR mode hints: [%s]\n",
          fi_tostr(&(hints->domain_attr->mr_mode), FI_TYPE_MR_MODE));
  LCI_Log(LOG_INFO, "ofi", "MR mode provided: [%s]\n",
          fi_tostr(&(ofi_info->domain_attr->mr_mode), FI_TYPE_MR_MODE));
  LCI_Log(LOG_INFO, "ofi", "Thread mode: %s\n",
          fi_tostr(&(ofi_info->domain_attr->threading), FI_TYPE_THREADING));
  LCI_Log(
      LOG_INFO, "ofi", "Control progress mode: %s\n",
      fi_tostr(&(ofi_info->domain_attr->control_progress), FI_TYPE_PROGRESS));
  LCI_Log(LOG_INFO, "ofi", "Data progress mode: %s\n",
          fi_tostr(&(ofi_info->domain_attr->data_progress), FI_TYPE_PROGRESS));
  LCI_Log(LOG_INFO, "ofi", "Capacities: %s\n",
          fi_tostr(&(ofi_info->caps), FI_TYPE_CAPS));
  LCI_Log(LOG_INFO, "ofi", "Mode: %s\n",
          fi_tostr(&(ofi_info->mode), FI_TYPE_MODE));
  LCI_Log(LOG_INFO, "ofi", "CQ data: %zu bytes; rank from %s\n",
          ofi_info->domain_attr->cq_data_size,
          rank_from_src ? "FI_SOURCE" : "CQ data");
  LCI_Log(LOG_DEBUG, "ofi", "Fi_info provided: %s\n",
          fi_tostr(ofi_info, FI_TYPE_INFO));
  LCI_Log(LOG_DEBUG, "ofi", "Fabric attributes: %s\n",
          fi_tostr(ofi_info->fabric_attr, FI_TYPE_FABRIC_ATTR));
  LCI_Log(LOG_DEBUG, "ofi", "Domain attributes: %s\n",
          fi_tostr(ofi_info->domain_attr, FI_TYPE_DOMAIN_ATTR));
  LCI_Log(LOG_DEBUG, "ofi", "Endpoint attributes: %s\n",
          fi_tostr(ofi_info->ep_attr, FI_TYPE_EP_ATTR));
  LCI_Assert(ofi_info->domain_attr->cq_data_size >= 4,
             "cq_data_size (%zu) is too small!\n",
             ofi_info->domain_attr->cq_data_size);
  LCI_Assert(ofi_info->domain_attr->mr_key_size <= 8,
             "mr_key_size (%lu) is too large!\n",
             ofi_info->domain_attr->mr_key_size);
  fi_freeinfo(hints);
  if (ofi_info->tx_attr->inject_size < attr.max_inject_size) {
    LCI_Log(LOG_INFO, "ofi",
            "Reduce max_inject_size to %lu "
            "as required by the libfabric inject_size attribute\n",
            ofi_info->tx_attr->inject_size);
    attr.max_inject_size = ofi_info->tx_attr->inject_size;
  }

  // Create libfabric obj.
  FI_SAFECALL(fi_fabric(ofi_info->fabric_attr, &ofi_fabric, nullptr));

  if (ofi_info->ep_attr->max_msg_size < attr.max_msg_size) {
    attr.max_msg_size = ofi_info->ep_attr->max_msg_size;
    LCI_Log(
        LOG_INFO, "ofi",
        "Reduce max_msg_size to %lu "
        "as required by the libfabric max_msg_size attribute. Turn off this "
        "warning by `export LCI_MAX_SINGLE_MESSAGE_SIZE=%lu`\n",
        attr.max_msg_size, attr.max_msg_size);
  }
  // Check put with immediate support.
  attr.support_putimm = true;
  std::string prov_name = ofi_info->fabric_attr->prov_name;
  if (prov_name == "cxi") {
    // RMA CQ data on cxi requires provider keys.
    attr.support_putimm =
        cxi_writedata_requested &&
        ofi_info->domain_attr->cq_data_size >= sizeof(net_imm_data_t) &&
        (ofi_info->domain_attr->mr_mode & FI_MR_PROV_KEY);
  } else if (prov_name == "tcp" || prov_name.rfind("tcp;", 0) == 0) {
    if (major < 1 || (major == 1 && minor < 12)) {
      LCI_Warn(
          "TCP provider with libfabric < 1.12 has issues with small-size put "
          "with signal. Please consider upgrading libfabric to >= 1.12 or "
          "switch to another provider by setting the env variable "
          "LCI_OFI_PROVIDER_HINT_DEFAULT.\n");
      attr.support_putimm = false;
    }
  }
}

ofi_net_context_impl_t::~ofi_net_context_impl_t()
{
  FI_SAFECALL(fi_close((struct fid*)&ofi_fabric->fid));
  fi_freeinfo(ofi_info);
}

device_t ofi_net_context_impl_t::alloc_device(device_t::attr_t attr)
{
  device_t ret;
  ret.p_impl = new ofi_device_impl_t(net_context, attr);
  return ret;
}

std::atomic<uint64_t> ofi_device_impl_t::g_next_rdma_key(0);

ofi_device_impl_t::ofi_device_impl_t(net_context_t context_,
                                     device_t::attr_t attr_)
    : device_impl_t(context_, attr_), ofi_lock_mode(attr.ofi_lock_mode)
{
  auto p_ofi_context = static_cast<ofi_net_context_impl_t*>(net_context.p_impl);
  ofi_domain_attr = p_ofi_context->ofi_info->domain_attr;
  use_op_ctx = p_ofi_context->use_op_ctx;
  rank_from_src = p_ofi_context->rank_from_src;
  can_register_device_memory = p_ofi_context->can_register_device_memory;
  // Create domain.
  FI_SAFECALL(fi_domain(p_ofi_context->ofi_fabric, p_ofi_context->ofi_info,
                        &ofi_domain, nullptr));

  // Create end-point;
  if (p_ofi_context->ofi_info->tx_attr->size < attr.net_max_sends) {
    LCI_Log(LOG_INFO, "ofi",
            "Reduce net_max_sends to %lu "
            "as required by the libfabric tx_attr size\n",
            attr.net_max_sends);
    attr.net_max_sends = p_ofi_context->ofi_info->tx_attr->size;
  }
  if (p_ofi_context->ofi_info->rx_attr->size < attr.net_max_recvs) {
    LCI_Log(LOG_INFO, "ofi",
            "Reduce net_max_recvs to %lu "
            "as required by the libfabric rx_attr size\n",
            attr.net_max_recvs);
    attr.net_max_recvs = p_ofi_context->ofi_info->rx_attr->size;
  }
  p_ofi_context->ofi_info->tx_attr->size = attr.net_max_sends;
  p_ofi_context->ofi_info->rx_attr->size = attr.net_max_recvs;
  FI_SAFECALL(
      fi_endpoint(ofi_domain, p_ofi_context->ofi_info, &ofi_ep, nullptr));

  // Create cq.
  struct fi_cq_attr cq_attr;
  memset(&cq_attr, 0, sizeof(struct fi_cq_attr));
  cq_attr.format = FI_CQ_FORMAT_DATA;
  cq_attr.size = attr.net_max_cqes;
  FI_SAFECALL(fi_cq_open(ofi_domain, &cq_attr, &ofi_cq, nullptr));

  // Bind my ep to cq.
  FI_SAFECALL(fi_ep_bind(ofi_ep, (fid_t)ofi_cq, FI_TRANSMIT | FI_RECV));

  struct fi_av_attr av_attr;
  memset(&av_attr, 0, sizeof(av_attr));
  // A table AV makes the fi_addr of rank i equal to i, which is how
  // rank_from_src maps a completion's source address back to a rank.
  av_attr.type = rank_from_src ? FI_AV_TABLE : FI_AV_UNSPEC;
  FI_SAFECALL(fi_av_open(ofi_domain, &av_attr, &ofi_av, nullptr));
  FI_SAFECALL(fi_ep_bind(ofi_ep, (fid_t)ofi_av, 0));
  FI_SAFECALL(fi_enable(ofi_ep));

  // Now exchange end-point address.
  size_t addrlen = 0;
  fi_getname((fid_t)ofi_ep, nullptr, &addrlen);
  LCI_Log(LOG_INFO, "ofi", "addrlen = %lu\n", addrlen);

  int rank = get_rank_me();
  int nranks = get_rank_n();
  peer_addrs.resize(nranks);
  struct bootstrap_metadata_t {
    int source_rank;
    int uid;
    size_t addrlen;
  };
  bootstrap_metadata_t metadata = {};
  metadata.source_rank = rank;
  metadata.uid = attr.uid;
  metadata.addrlen = addrlen;
  std::vector<bootstrap_metadata_t> all_metadata(nranks);
  bootstrap::allgather(&metadata, all_metadata.data(), sizeof(metadata));

  size_t max_addrlen = 0;
  for (int i = 0; i < nranks; i++) {
    LCI_Assert(all_metadata[i].source_rank == i,
               "Unexpected source rank %d, expected %d\n",
               all_metadata[i].source_rank, i);
    LCI_Assert(all_metadata[i].uid == attr.uid,
               "Unexpected uid %d, expected %d\n", all_metadata[i].uid,
               attr.uid);
    max_addrlen = std::max(max_addrlen, all_metadata[i].addrlen);
  }

  std::vector<char> my_addr(max_addrlen, 0);
  FI_SAFECALL(fi_getname((fid_t)ofi_ep, my_addr.data(), &addrlen));
  std::vector<char> all_addrs(nranks * max_addrlen);
  bootstrap::allgather(my_addr.data(), all_addrs.data(), max_addrlen);

  for (int i = 0; i < nranks; i++) {
    void* peer_addr = all_addrs.data() + i * max_addrlen;
    int ret = fi_av_insert(ofi_av, peer_addr, 1, &peer_addrs[i], 0, nullptr);
    LCI_Assert(ret == 1, "fi_av_insert failed! ret = %d\n", ret);
    LCI_Assert(!rank_from_src || peer_addrs[i] == (fi_addr_t)i,
               "FI_AV_TABLE: expected fi_addr == rank (%d), got %lu\n", i,
               (unsigned long)peer_addrs[i]);
  }
  // LCT_pmi_barrier();
}

ofi_device_impl_t::~ofi_device_impl_t()
{
  // LCT_pmi_barrier();
  FI_SAFECALL(fi_close((struct fid*)&ofi_ep->fid));
  FI_SAFECALL(fi_close((struct fid*)&ofi_cq->fid));
  FI_SAFECALL(fi_close((struct fid*)&ofi_av->fid));
  FI_SAFECALL(fi_close((struct fid*)&ofi_domain->fid));
}

endpoint_t ofi_device_impl_t::alloc_endpoint_impl(endpoint_t::attr_t attr)
{
  endpoint_t ret;
  ret.p_impl = new ofi_endpoint_impl_t(device, attr);
  return ret;
}

mr_t ofi_device_impl_t::register_memory_impl(void* buffer, size_t size,
                                             bool allow_fail)
{
  uint64_t rdma_key;
  if (ofi_domain_attr->mr_mode & FI_MR_PROV_KEY) {
    rdma_key = 0;
  } else {
    rdma_key = g_next_rdma_key++;
  }

  mr_t ret;
  ret.p_impl = new ofi_mr_impl_t();

  struct fi_mr_attr mr_attr;
  memset(&mr_attr, 0, sizeof(mr_attr));
  struct iovec iov;
  iov.iov_base = buffer;
  iov.iov_len = size;
  mr_attr.mr_iov = &iov;
  mr_attr.iov_count = 1;
  mr_attr.access = FI_RMA | FI_SEND | FI_RECV | FI_READ | FI_WRITE |
                   FI_REMOTE_WRITE | FI_REMOTE_READ;
  mr_attr.requested_key = rdma_key;
  mr_attr.iface = FI_HMEM_SYSTEM;
#if defined(LCI_USE_CUDA) || defined(LCI_USE_HIP)
  ret.get_impl()->acc_attr = accelerator::get_buffer_attr(buffer);
  if (ret.get_impl()->acc_attr.type == accelerator::buffer_type_t::DEVICE) {
    if (!can_register_device_memory) {
      // The provider was opened without FI_HMEM; it would treat the device
      // pointer as host memory or fail with an unrelated error.
      LCI_Assert(allow_fail,
                 "register_memory_impl(%p, %lu): the OFI provider cannot "
                 "register device memory (no FI_HMEM)\n",
                 buffer, size);
      LCI_Log(LOG_INFO, "mr",
              "register_memory_impl(%p, %lu): the OFI provider cannot "
              "register device memory (no FI_HMEM)\n",
              buffer, size);
      delete static_cast<ofi_mr_impl_t*>(ret.p_impl);
      return mr_t();
    }
#ifdef LCI_USE_CUDA
    mr_attr.iface = FI_HMEM_CUDA;
    mr_attr.device.cuda = ret.get_impl()->acc_attr.device;
#elif defined(LCI_USE_HIP)
    mr_attr.iface = FI_HMEM_ROCR;
#if defined(FI_MAJOR_VERSION) && defined(FI_MINOR_VERSION) && \
    (FI_MAJOR_VERSION > 2 || (FI_MAJOR_VERSION == 2 && FI_MINOR_VERSION >= 5))
    mr_attr.device.rocr = ret.get_impl()->acc_attr.device;
#else
    // Older libfabric headers do not expose the ROCR-specific union member.
    mr_attr.device.reserved = ret.get_impl()->acc_attr.device;
#endif
#endif
  }
#endif  // LCI_USE_CUDA || LCI_USE_HIP

  struct fid_mr* ofi_mr;
  {
    ofi_lock_guard_t lock_guard(ofi_lock_mode, LCI_NET_LOCK_MR, lock);
    int err = fi_mr_regattr(ofi_domain, &mr_attr, 0, &ofi_mr);
    if (err == 0 && (ofi_domain_attr->mr_mode & FI_MR_ENDPOINT)) {
      err = fi_mr_bind(ofi_mr, &ofi_ep->fid, 0);
      if (err == 0) err = fi_mr_enable(ofi_mr);
      if (err != 0) FI_SAFECALL(fi_close(&ofi_mr->fid));
    }
    if (err != 0) {
      delete static_cast<ofi_mr_impl_t*>(ret.p_impl);
      LCI_Assert(allow_fail,
                 "register_memory_impl(%p, %lu): Failed to register memory: "
                 "%s\n",
                 buffer, size, fi_strerror(err < 0 ? -err : err));
      LCI_Log(LOG_INFO, "mr",
              "register_memory_impl(%p, %lu): Failed to register memory: "
              "%s\n",
              buffer, size, fi_strerror(err < 0 ? -err : err));
      return mr_t();
    }
  }
  static_cast<ofi_mr_impl_t*>(ret.p_impl)->ofi_mr = ofi_mr;
  return ret;
}

void ofi_device_impl_t::deregister_memory_impl(mr_impl_t* mr_impl)
{
  auto p_ofi_mr = static_cast<ofi_mr_impl_t*>(mr_impl);
  {
    ofi_lock_guard_t lock_guard(ofi_lock_mode, LCI_NET_LOCK_MR, lock);
    FI_SAFECALL(fi_close(&p_ofi_mr->ofi_mr->fid));
  }
  delete p_ofi_mr;
}

ofi_endpoint_impl_t::ofi_endpoint_impl_t(device_t device_, attr_t attr_)
    : endpoint_impl_t(device_, attr_),
      p_ofi_device(reinterpret_cast<ofi_device_impl_t*>(device.p_impl)),
      ofi_domain_attr(p_ofi_device->ofi_domain_attr),
      ofi_ep(p_ofi_device->ofi_ep),
      peer_addrs(p_ofi_device->peer_addrs),
      ofi_lock_mode(p_ofi_device->ofi_lock_mode),
      lock(p_ofi_device->lock)
{
  my_rank = get_rank_me();
  rank_cq_bits = p_ofi_device->rank_from_src ? 0 : (uint64_t)my_rank << 32;
}

ofi_endpoint_impl_t::~ofi_endpoint_impl_t() {}
}  // namespace lci
