#include "retro/ObjectStore.hpp"

#include <functional>
#include <stdexcept>

namespace retro {
class CObjectReference {
public:
  const SObjectTag tag;
  CObjectReference(SObjectTag key, std::shared_ptr< IFactory > factory, CVParamTransfer parameters,
                   std::function< void(const SObjectTag&) > release)
  : tag(key)
  , m_factory(std::move(factory))
  , m_parameters(std::move(parameters))
  , m_release(std::move(release)) {}
  ~CObjectReference() { m_release(tag); }

  std::shared_ptr< const std::any > Load() {
    std::lock_guard guard(m_mutex);
    if (auto object = m_object.lock())
      return object;
    if (m_loading)
      throw std::runtime_error("cyclic resource dependency");
    m_loading = true;
    try {
      auto object = m_factory->Build(tag, m_parameters);
      if (!object)
        throw std::runtime_error("resource factory returned no object");
      m_object = object;
      m_loading = false;
      return object;
    } catch (...) {
      m_loading = false;
      throw;
    }
  }

  bool IsLoaded() const {
    std::lock_guard guard(m_mutex);
    return !m_object.expired();
  }

private:
  std::shared_ptr< IFactory > m_factory;
  CVParamTransfer m_parameters;
  std::weak_ptr< const std::any > m_object;
  mutable std::recursive_mutex m_mutex;
  bool m_loading = false;
  std::function< void(const SObjectTag&) > m_release;
};

CToken::CToken(std::shared_ptr< CObjectReference > reference) : m_reference(std::move(reference)) {}
const SObjectTag& CToken::GetTag() const {
  if (!m_reference)
    throw std::runtime_error("empty resource token");
  return m_reference->tag;
}
bool CToken::IsLoaded() const { return m_reference && m_reference->IsLoaded(); }
void CToken::Lock() {
  if (!m_reference)
    throw std::runtime_error("empty resource token");
  if (!m_object)
    m_object = m_reference->Load();
}
const std::any& CToken::GetObj() {
  Lock();
  return *m_object;
}

struct CObjectPool::SState {
  std::shared_ptr< IFactory > factory;
  CVParamTransfer defaults;
  std::map< SObjectTag, std::weak_ptr< CObjectReference > > entries;
  std::mutex mutex;
  void RemoveExpired(const SObjectTag& tag) {
    std::lock_guard guard(mutex);
    auto it = entries.find(tag);
    if (it != entries.end() && it->second.expired())
      entries.erase(it);
  }
};

CObjectPool::CObjectPool(std::shared_ptr< IFactory > factory, CVParamTransfer defaults)
: m_state(std::make_shared< SState >()) {
  if (!factory)
    throw std::invalid_argument("object pool requires a factory");
  m_state->factory = std::move(factory);
  m_state->defaults = std::move(defaults);
}

CToken CObjectPool::GetObj(const SObjectTag& tag, const CVParamTransfer& params) {
  std::lock_guard guard(m_state->mutex);
  auto& entry = m_state->entries[tag];
  if (auto existing = entry.lock())
    return CToken(std::move(existing));
  auto reference = std::make_shared< CObjectReference >(
      tag, m_state->factory, params, [owner = std::weak_ptr(m_state)](const SObjectTag& key) {
        if (auto state = owner.lock())
          state->RemoveExpired(key);
      });
  entry = reference;
  return CToken(std::move(reference));
}
CToken CObjectPool::GetObj(const SObjectTag& tag) { return GetObj(tag, m_state->defaults); }
CToken CObjectPool::GetObj(const char* name) { return GetObj(name, m_state->defaults); }
CToken CObjectPool::GetObj(const char* name, const CVParamTransfer& params) {
  if (!name)
    return {};
  auto key = m_state->factory->GetResourceIdByName(name);
  return key ? GetObj(*key, params) : CToken{};
}
bool CObjectPool::HasObject(const SObjectTag& tag) const {
  {
    std::lock_guard guard(m_state->mutex);
    auto it = m_state->entries.find(tag);
    if (it != m_state->entries.end() && !it->second.expired())
      return true;
  }
  return GetFactory().CanBuild(tag);
}
bool CObjectPool::ObjectIsLive(const SObjectTag& tag) const {
  std::shared_ptr< CObjectReference > ref;
  {
    std::lock_guard guard(m_state->mutex);
    auto it = m_state->entries.find(tag);
    if (it != m_state->entries.end())
      ref = it->second.lock();
  }
  return ref && ref->IsLoaded();
}
IFactory& CObjectPool::GetFactory() const { return *m_state->factory; }
void CObjectPool::Flush() {
  std::lock_guard guard(m_state->mutex);
  std::erase_if(m_state->entries, [](const auto& entry) { return entry.second.expired(); });
}
void CObjectPool::ObjectUnreferenced(const SObjectTag& tag) { m_state->RemoveExpired(tag); }
} // namespace retro
