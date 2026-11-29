#include "ECS/Coordinator.h"
#include <stdexcept>
#include <iostream>
ECS::Coordinator& ECS::Coordinator::GetInstance(){static Coordinator c;return c;}
struct A {int value=0;};struct B {int value=0;};
struct S:ECS::System{int added=0,removed=0;void OnEntityAdded(ECS::Entity e)override{auto& c=ECS::Coordinator::GetInstance();if(!c.HasComponent<A>(e)||!c.HasComponent<B>(e))throw std::runtime_error("partial entity published");++added;}void OnEntityRemoved(ECS::Entity)override{++removed;}};
void Check(bool b){if(!b)throw std::runtime_error("construction contract failed");}
int main(){auto& c=ECS::Coordinator::GetInstance();c.Init();c.RegisterComponent<A>();c.RegisterComponent<B>();auto sys=c.RegisterSystem<S>();ECS::Signature s;s.set(c.GetComponentType<A>());s.set(c.GetComponentType<B>());c.SetSystemSignature<S>(s);
 auto e=c.CreateEntity();auto count=c.SignatureDispatchCount();{
 ECS::Coordinator::ConstructionBatch batch(c);c.AddComponent(e,A{17});{
 ECS::Coordinator::ConstructionBatch nested(c);c.AddComponent(e,B{29});c.RemoveComponent<B>(e);c.AddComponent(e,B{31});}
 Check(sys->m_Entities.empty());Check(c.GetComponent<A>(e).value==17);Check(c.GetComponent<B>(e).value==31);}
 Check(c.SignatureDispatchCount()==count+1);Check(sys->added==1);Check(sys->m_Entities.contains(e));
 {ECS::Coordinator::ConstructionBatch batch(c);c.RemoveComponent<B>(e);c.AddComponent(e,B{3});}Check(sys->added==1&&sys->removed==0);
 ECS::EntityHandle stale;{ECS::Coordinator::ConstructionBatch batch(c);auto x=c.CreateEntity();stale=c.GetEntityHandle(x);c.AddComponent(x,A{});c.DestroyEntity(x);auto y=c.CreateEntity();c.AddComponent(y,A{});c.AddComponent(y,B{});}Check(!c.IsAlive(stale));Check(sys->m_Entities.size()==2);
 try{ECS::Coordinator::ConstructionBatch batch(c);auto y=c.CreateEntity();c.AddComponent(y,A{});throw std::runtime_error("abort");}catch(const std::runtime_error&){}Check(sys->m_Entities.size()==2);
 c.DestroyEntity(e);Check(sys->removed==1);std::cout<<"Nested commit, coalescing, lifetime, callback completeness and exception unwinding passed\n";
}
