#pragma once

#include "libchirp/ChirpCommon.hpp"

#include <any>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace retro {
struct SObjectTag {
  chirp::FourCC type;
  u64 id;
  bool operator<(const SObjectTag& other) const {
    return id != other.id ? id < other.id : type < other.type;
  }
  bool operator==(const SObjectTag&) const = default;
};

using CVParamTransfer = std::shared_ptr< const std::any >;
class IFactory {
public:
  virtual ~IFactory() = default;
  virtual bool CanBuild(const SObjectTag&) const = 0;
  virtual std::optional< SObjectTag > GetResourceIdByName(std::string_view) const = 0;
  virtual std::shared_ptr< const std::any > Build(const SObjectTag&, const CVParamTransfer&) = 0;
};

class CObjectReference;
class CToken {
  friend class CObjectPool;
  std::shared_ptr< CObjectReference > m_reference;
  std::shared_ptr< const std::any > m_object;

  explicit CToken(std::shared_ptr< CObjectReference > reference);

public:
  CToken() = default;
  bool HasReference() const { return bool(m_reference); }
  const SObjectTag& GetTag() const;
  bool IsLoaded() const;
  bool IsLocked() const { return bool(m_object); }
  void Lock();
  void Unlock() { m_object.reset(); }
  const std::any& GetObj();
};

class IObjectStore {
public:
  virtual ~IObjectStore() = default;
  virtual CToken GetObj(const SObjectTag&, const CVParamTransfer&) = 0;
  virtual CToken GetObj(const SObjectTag&) = 0;
  virtual CToken GetObj(const char*) = 0;
  virtual CToken GetObj(const char*, const CVParamTransfer&) = 0;
  virtual bool HasObject(const SObjectTag&) const = 0;
  virtual bool ObjectIsLive(const SObjectTag&) const = 0;
  virtual IFactory& GetFactory() const = 0;
  virtual void Flush() = 0;
  virtual void ObjectUnreferenced(const SObjectTag&) = 0;
};

class CObjectPool final : public IObjectStore {
  struct SState;
  std::shared_ptr< SState > m_state;

public:
  explicit CObjectPool(std::shared_ptr< IFactory > factory, CVParamTransfer defaults = {});
  CToken GetObj(const SObjectTag&, const CVParamTransfer&) override;
  CToken GetObj(const SObjectTag&) override;
  CToken GetObj(const char*) override;
  CToken GetObj(const char*, const CVParamTransfer&) override;
  bool HasObject(const SObjectTag&) const override;
  bool ObjectIsLive(const SObjectTag&) const override;
  IFactory& GetFactory() const override;
  void Flush() override;
  void ObjectUnreferenced(const SObjectTag&) override;
};
} // namespace retro
