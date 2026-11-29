#pragma once
#include "Platform/Export.h"

#include "Types.h"
#include "ComponentArray.h"
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include <typeindex>
#include <atomic>
#include <cstdint>
#include <stdexcept>

namespace ECS {

class MIKAN_API ComponentManager {
public:
    ComponentManager()
        : m_InstanceGeneration(s_NextInstanceGeneration.fetch_add(1, std::memory_order_relaxed)) {}

    template<typename T>
    void RegisterComponent() {
        std::string typeName = typeid(T).name();
        if (m_ComponentTypes.find(typeName) != m_ComponentTypes.end()) {
            throw std::logic_error("Registering component type more than once: " + typeName);
        }
        if (m_FreeComponentTypes.empty() && m_NextComponentType >= MAX_COMPONENTS) {
            throw std::overflow_error("ECS component signature capacity exhausted");
        }

        // Construct first: a throwing component constructor must not consume a slot.
        auto array = std::make_shared<ComponentArray<T>>();
        const bool reused = !m_FreeComponentTypes.empty();
        const ComponentType typeId = reused ? m_FreeComponentTypes.back() : m_NextComponentType;
        m_ComponentTypes.insert({typeName, typeId});
        m_ComponentArrays.insert({typeName, std::move(array)});

        // Existing type IDs never move when a plugin releases one of its slots.
        if (reused) {
            m_TypeNamesById[typeId] = typeName;
            m_FreeComponentTypes.pop_back();
        } else {
            m_TypeNamesById.push_back(typeName);
            ++m_NextComponentType;
        }
        ++m_RegistryRevision;
    }

    // Destroy all instances and unregister dependent systems before releasing a
    // plugin component. The empty array's destructor must run before dlclose.
    template<typename T>
    bool UnregisterComponent() {
        const std::string typeName = typeid(T).name();
        const auto type = m_ComponentTypes.find(typeName);
        if (type == m_ComponentTypes.end()) return false;
        const auto array = m_ComponentArrays.find(typeName);
        if (std::static_pointer_cast<ComponentArray<T>>(array->second)->GetSize() != 0) {
            throw std::logic_error("Cannot unregister component with live instances: " + typeName);
        }
        const ComponentType typeId = type->second;
        m_FreeComponentTypes.push_back(typeId);
        m_ComponentTypes.erase(type);
        m_TypeNamesById[typeId].clear();
        ++m_RegistryRevision;
        m_ComponentArrays.erase(array);
        return true;
    }

    template<typename T>
    ComponentType GetComponentType() {
        // ComponentManager 会在场景重建时重新创建。不要用对象地址作为缓存身份，
        // 因为分配器可能让新实例复用旧地址。
        static ComponentManager* boundInstance = nullptr;
        static ComponentType cachedType = 0;
        static std::uint64_t boundGeneration = 0;
        static std::uint64_t boundRevision = 0;
        static bool resolved = false;
        if (resolved && boundInstance == this && boundGeneration == m_InstanceGeneration &&
            boundRevision == m_RegistryRevision) {
            return cachedType;
        }

        std::string typeName = typeid(T).name();
        auto it = m_ComponentTypes.find(typeName);
        if (it == m_ComponentTypes.end()) {
            throw std::logic_error("Component not registered before use: " + typeName);
        }
        boundInstance = this;
        boundGeneration = m_InstanceGeneration;
        boundRevision = m_RegistryRevision;
        cachedType = it->second;
        resolved = true;
        return cachedType;
    }

    template<typename T>
    void AddComponent(Entity entity, T component) {
        GetComponentArray<T>()->InsertData(entity, std::move(component));
    }

    template<typename T>
    void RemoveComponent(Entity entity) {
        GetComponentArray<T>()->RemoveData(entity);
    }

    template<typename T>
    T& GetComponent(Entity entity) {
        return GetComponentArray<T>()->GetData(entity);
    }

    template<typename T>
    bool HasComponent(Entity entity) {
        return GetComponentArray<T>()->HasData(entity);
    }

    void EntityDestroyed(Entity entity) {
        for (auto const& pair : m_ComponentArrays) {
            auto const& component = pair.second;
            component->EntityDestroyed(entity);
        }
    }

    // 按组件类型名(非模板)查询实体是否已挂载该组件(编辑器增删组件用)
    bool HasComponentByName(Entity entity, const std::string& typeName) {
        auto it = m_ComponentArrays.find(typeName);
        if (it == m_ComponentArrays.end()) {
            return false;
        }
        return it->second->HasData(entity);
    }

    // 按组件类型名(非模板)获取组件实例指针(反射通用渲染器用;无效返回 nullptr)
    void* GetComponentRaw(Entity entity, const std::string& typeName) {
        auto it = m_ComponentArrays.find(typeName);
        if (it == m_ComponentArrays.end()) {
            return nullptr;
        }
        return it->second->GetRawData(entity);
    }

    // 组件类型ID → typeid 名(注册顺序反查,编辑器通用展示用)
    const std::string& GetComponentTypeName(ComponentType typeId) const {
        if (typeId >= m_TypeNamesById.size()) {
            throw std::out_of_range("Component type id out of range");
        }
        return m_TypeNamesById[typeId];
    }

private:
    inline static std::atomic<std::uint64_t> s_NextInstanceGeneration{1};
    const std::uint64_t m_InstanceGeneration;
    std::uint64_t m_RegistryRevision = 0;

    // 组件类型名称到ID的映射 (std::string so the key matches across DLLs)
    std::unordered_map<std::string, ComponentType> m_ComponentTypes{};

    // 组件类型名称到组件数组的映射 (std::string so the key matches across DLLs)
    std::unordered_map<std::string, std::shared_ptr<IComponentArray>> m_ComponentArrays{};

    // 下一个组件类型ID
    ComponentType m_NextComponentType{};
    std::vector<ComponentType> m_FreeComponentTypes{};

    // 注册顺序 → typeid 名(与 ComponentType ID 一一对应,供反向查询)
    std::vector<std::string> m_TypeNamesById{};

    template<typename T>
    ComponentArray<T>* GetComponentArray() {
        // 缓存按实例代际绑定。仅比较 this 不够：场景重建时新对象可能复用同一地址，
        // 这会让缓存继续持有旧场景的 ComponentArray。
        static ComponentManager* boundInstance = nullptr;
        // Neither an owning pointer nor a weak control block may escape the
        // plugin's lifetime. The registry owns the array; revision/generation
        // checks protect this non-owning cache on the ECS main thread.
        static ComponentArray<T>* cachedArray = nullptr;
        static std::uint64_t boundGeneration = 0;
        static std::uint64_t boundRevision = 0;
        if (boundInstance == this && boundGeneration == m_InstanceGeneration &&
            boundRevision == m_RegistryRevision && cachedArray) {
            return cachedArray;
        }

        const char* typeName = typeid(T).name();
        auto it = m_ComponentArrays.find(typeName);
        if (it == m_ComponentArrays.end()) {
            throw std::logic_error("Component array not registered before use: " + std::string(typeName));
        }
        boundInstance = this;
        boundGeneration = m_InstanceGeneration;
        boundRevision = m_RegistryRevision;
        cachedArray = static_cast<ComponentArray<T>*>(it->second.get());
        return cachedArray;
    }
};

} // namespace ECS
