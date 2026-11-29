#include "ECS/Coordinator.h"

#include <iostream>
#include <new>
#include <stdexcept>
#include <utility>

// This test can run without linking the runtime DLL. A normal runtime-linked
// test target should omit MIKAN_ECS_REGISTRATION_TEST_STANDALONE.
#ifdef MIKAN_ECS_REGISTRATION_TEST_STANDALONE
ECS::Coordinator& ECS::Coordinator::GetInstance() {
    static Coordinator coordinator;
    return coordinator;
}
#endif

namespace {
void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<typename Exception, typename F>
void ExpectThrow(F&& action, const char* message) {
    try { action(); }
    catch (const Exception&) { return; }
    throw std::runtime_error(message);
}

struct CoreA { int value = 0; };
struct CoreB { int value = 0; };
struct PluginA { int value = 0; };
struct PluginB { int value = 0; };
struct Absent {};

struct TrackedComponent {
    inline static int live = 0;
    int value = 0;
    TrackedComponent() { ++live; }
    TrackedComponent(const TrackedComponent& other) : value(other.value) { ++live; }
    TrackedComponent(TrackedComponent&& other) noexcept : value(other.value) { ++live; }
    TrackedComponent& operator=(const TrackedComponent&) = default;
    TrackedComponent& operator=(TrackedComponent&&) = default;
    ~TrackedComponent() { --live; }
};

struct PluginSystem : ECS::System {
    inline static int destroyed = 0;
    int removed = 0;
    ~PluginSystem() override { ++destroyed; }
    void OnEntityRemoved(ECS::Entity) override { ++removed; }
};

template<std::size_t Index> struct CapacityComponent { int value = 0; };
template<std::size_t... Indices>
void FillCapacity(ECS::ComponentManager& manager, std::index_sequence<Indices...>) {
    (manager.RegisterComponent<CapacityComponent<Indices>>(), ...);
}

void ComponentReleaseAndCache() {
    ECS::ComponentManager manager;
    Check(!manager.UnregisterComponent<Absent>(), "Unknown component should be harmless");
    manager.RegisterComponent<CoreA>();
    manager.RegisterComponent<PluginA>();
    manager.RegisterComponent<CoreB>();
    const auto coreA = manager.GetComponentType<CoreA>();
    const auto pluginA = manager.GetComponentType<PluginA>();
    const auto coreB = manager.GetComponentType<CoreB>();
    manager.AddComponent<PluginA>(3, {31});
    Check(manager.GetComponent<PluginA>(3).value == 31, "Prime component-array cache");
    ExpectThrow<std::logic_error>([&] { manager.UnregisterComponent<PluginA>(); },
                                 "Nonempty component removal must be rejected");
    Check(manager.GetComponent<PluginA>(3).value == 31, "Rejected removal must preserve data");
    manager.RemoveComponent<PluginA>(3);
    Check(manager.UnregisterComponent<PluginA>(), "Empty plugin component should unregister");
    Check(manager.GetComponentTypeName(pluginA).empty(), "Released slot should have no name");
    Check(!manager.UnregisterComponent<PluginA>(), "Repeated removal should be harmless");
    ExpectThrow<std::logic_error>([&] { manager.GetComponentType<PluginA>(); },
                                 "Cached ID must not survive unregister");
    ExpectThrow<std::logic_error>([&] { manager.HasComponent<PluginA>(3); },
                                 "Cached array must not survive unregister");

    manager.RegisterComponent<PluginB>();
    Check(manager.GetComponentType<PluginB>() == pluginA, "A released bit should be reused");
    manager.RegisterComponent<PluginA>();
    Check(manager.GetComponentType<PluginA>() != pluginA, "Old T now needs a fresh cached ID");
    Check(manager.GetComponentType<CoreA>() == coreA && manager.GetComponentType<CoreB>() == coreB,
          "Other component IDs must not move");
    manager.AddComponent<PluginA>(3, {71});
    manager.AddComponent<PluginB>(4, {82});
    Check(manager.GetComponent<PluginA>(3).value == 71 && manager.GetComponent<PluginB>(4).value == 82,
          "Array cache must resolve the new allocation without aliasing another component");
    manager.EntityDestroyed(3);
    manager.EntityDestroyed(4);
    manager.UnregisterComponent<PluginA>();
    manager.UnregisterComponent<PluginB>();

    for (int reload = 0; reload < 256; ++reload) {
        manager.RegisterComponent<PluginA>();
        manager.AddComponent<PluginA>(1, {reload});
        Check(manager.GetComponent<PluginA>(1).value == reload, "Repeated registration lost data");
        manager.EntityDestroyed(1);
        manager.UnregisterComponent<PluginA>();
    }
}

void ArrayDestructorAndInstanceGeneration() {
    Check(TrackedComponent::live == 0, "Tracked test starts with no array");
    {
        ECS::ComponentManager manager;
        manager.RegisterComponent<TrackedComponent>();
        manager.AddComponent<TrackedComponent>(1, {});
        manager.GetComponent<TrackedComponent>(1).value = 9;
        manager.EntityDestroyed(1);
        Check(TrackedComponent::live == static_cast<int>(ECS::MAX_ENTITIES), "Array still exists before unregister");
        manager.UnregisterComponent<TrackedComponent>();
        Check(TrackedComponent::live == 0, "No static owning cache may retain the array");
    }

    alignas(ECS::ComponentManager) unsigned char storage[sizeof(ECS::ComponentManager)];
    auto* first = new (storage) ECS::ComponentManager;
    first->RegisterComponent<TrackedComponent>();
    first->AddComponent<TrackedComponent>(2, {});
    first->GetComponent<TrackedComponent>(2).value = 13;
    const auto oldId = first->GetComponentType<TrackedComponent>();
    first->~ComponentManager();
    Check(TrackedComponent::live == 0, "Manager destruction must also release cached arrays");
    auto* second = new (storage) ECS::ComponentManager;
    second->RegisterComponent<CoreA>();
    second->RegisterComponent<TrackedComponent>();
    Check(second->GetComponentType<TrackedComponent>() != oldId, "Same-address manager needs a new generation");
    second->AddComponent<TrackedComponent>(2, {});
    Check(second->GetComponent<TrackedComponent>(2).value == 0, "Same-address manager must not reuse old data");
    second->~ComponentManager();
    Check(TrackedComponent::live == 0, "Second array should also be released");
}

void SystemReleaseAndSignature() {
    ECS::SystemManager manager;
    Check(!manager.UnregisterSystem<PluginSystem>(), "Unknown system should be harmless");
    const int before = PluginSystem::destroyed;
    auto system = manager.RegisterSystem<PluginSystem>();
    ECS::Signature oldSignature;
    oldSignature.set(2);
    manager.SetSignature<PluginSystem>(oldSignature);
    manager.EntitySignatureChanged(5, oldSignature);
    ExpectThrow<std::logic_error>([&] { manager.UnregisterSystem<PluginSystem>(); },
                                 "Nonempty system removal must be rejected");
    Check(manager.UsesComponent(2), "Registered system should expose its dependency");
    manager.EntityDestroyed(5);
    Check(system->removed == 1, "Entity cleanup should precede unregister");
    std::weak_ptr<PluginSystem> weak = system;
    system.reset();
    Check(manager.UnregisterSystem<PluginSystem>(), "Empty system should unregister");
    Check(weak.expired() && PluginSystem::destroyed == before + 1, "Manager must release its system reference");
    Check(!manager.UsesComponent(2), "Removed system signature must not retain a component dependency");
    Check(!manager.UnregisterSystem<PluginSystem>(), "Repeated system removal should be harmless");

    system = manager.RegisterSystem<PluginSystem>();
    ECS::Signature newSignature;
    newSignature.set(4);
    manager.SetSignature<PluginSystem>(newSignature);
    manager.EntitySignatureChanged(5, oldSignature);
    Check(system->m_Entities.empty(), "Re-registration must not reuse the old signature");
    manager.EntitySignatureChanged(5, newSignature);
    Check(system->m_Entities.count(5) == 1, "New signature must take effect");
    manager.EntityDestroyed(5);
    system.reset();
    manager.UnregisterSystem<PluginSystem>();
}

void CapacityAndCoordinatorOrder() {
    ECS::ComponentManager manager;
    FillCapacity(manager, std::make_index_sequence<ECS::MAX_COMPONENTS>{});
    ExpectThrow<std::overflow_error>([&] { manager.RegisterComponent<Absent>(); },
                                    "Signature capacity must still be enforced");
    const auto unchanged = manager.GetComponentType<CapacityComponent<63>>();
    const auto released = manager.GetComponentType<CapacityComponent<7>>();
    manager.UnregisterComponent<CapacityComponent<7>>();
    manager.RegisterComponent<Absent>();
    Check(manager.GetComponentType<Absent>() == released, "Full registry should still reuse a released slot");
    Check(manager.GetComponentType<CapacityComponent<63>>() == unchanged, "Reusing a slot cannot shift another type");

    auto& coordinator = ECS::Coordinator::GetInstance();
    Check(!coordinator.UnregisterComponent<Absent>() && !coordinator.UnregisterSystem<PluginSystem>(),
          "Uninitialized coordinator should allow harmless cleanup");
    coordinator.Init();
    coordinator.RegisterComponent<PluginA>();
    auto system = coordinator.RegisterSystem<PluginSystem>();
    ECS::Signature signature;
    signature.set(coordinator.GetComponentType<PluginA>());
    coordinator.SetSystemSignature<PluginSystem>(signature);
    ExpectThrow<std::logic_error>([&] { coordinator.UnregisterComponent<PluginA>(); },
                                 "A system must release its signature before a component bit is reused");
    const auto entity = coordinator.CreateEntity();
    coordinator.AddComponent<PluginA>(entity, {1});
    coordinator.DestroyEntity(entity);
    system.reset();
    Check(coordinator.UnregisterSystem<PluginSystem>(), "Coordinator should forward system cleanup");
    Check(coordinator.UnregisterComponent<PluginA>(), "Coordinator should forward component cleanup");
    Check(!coordinator.UnregisterComponent<PluginA>(), "Unknown coordinator component remains harmless");
}
}

int main() {
    try {
        ComponentReleaseAndCache();
        ArrayDestructorAndInstanceGeneration();
        SystemReleaseAndSignature();
        CapacityAndCoordinatorOrder();
        std::cout << "PASS ECS registration lifetime: release, cache invalidation, slot reuse and teardown order\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL ECS registration lifetime: " << error.what() << '\n';
        return 1;
    }
}
