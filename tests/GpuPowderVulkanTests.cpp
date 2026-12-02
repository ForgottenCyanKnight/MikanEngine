// Headless Vulkan verification, not a Linux game/package. Exercises the actual
// production compute shaders and GPU buffer rather than a second CPU simulator.
#include "Rendering/GpuPowderSimulation.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <numeric>
#include <stdexcept>

using Simulation = Rendering::GpuPowderSimulation;
void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void VkCheck(VkResult r) { Check(r == VK_SUCCESS, "Vulkan call failed"); }

struct Context {
    VkInstance instance{}; VkPhysicalDevice physical{}; VkDevice device{}; VkQueue queue{};
    uint32_t family{}; VkCommandPool pool{}; VkCommandBuffer command{}; VkFence fence{};
    Context() {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_0;
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; info.pApplicationInfo = &app;
        VkCheck(vkCreateInstance(&info,nullptr,&instance));
        uint32_t count=0; VkCheck(vkEnumeratePhysicalDevices(instance,&count,nullptr)); Check(count>0,"No Vulkan device");
        std::vector<VkPhysicalDevice> devices(count); VkCheck(vkEnumeratePhysicalDevices(instance,&count,devices.data()));
        physical=devices[0]; VkPhysicalDeviceProperties properties;vkGetPhysicalDeviceProperties(physical,&properties);
        std::cout << "device=" << properties.deviceName << " type=" << properties.deviceType << '\n';
        vkGetPhysicalDeviceQueueFamilyProperties(physical,&count,nullptr); std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical,&count,families.data());
        for (family=0;family<count;++family) if((families[family].queueFlags & (VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT)) == (VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT))break;
        Check(family<count,"No graphics+compute queue");
        float priority=1; VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex=family;q.queueCount=1;q.pQueuePriorities=&priority;
        VkDeviceCreateInfo d{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};d.queueCreateInfoCount=1;d.pQueueCreateInfos=&q;
        VkCheck(vkCreateDevice(physical,&d,nullptr,&device));vkGetDeviceQueue(device,family,0,&queue);
        VkCommandPoolCreateInfo p{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};p.queueFamilyIndex=family;p.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VkCheck(vkCreateCommandPool(device,&p,nullptr,&pool));
        VkCommandBufferAllocateInfo a{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};a.commandPool=pool;a.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;a.commandBufferCount=1;
        VkCheck(vkAllocateCommandBuffers(device,&a,&command));
        VkFenceCreateInfo f{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};VkCheck(vkCreateFence(device,&f,nullptr,&fence));
    }
    ~Context(){if(device){vkDeviceWaitIdle(device);vkDestroyFence(device,fence,nullptr);vkDestroyCommandPool(device,pool,nullptr);vkDestroyDevice(device,nullptr);}if(instance)vkDestroyInstance(instance,nullptr);}
    void Execute(const std::function<void(VkCommandBuffer)>& record) {
        VkCheck(vkResetCommandBuffer(command,0)); VkCommandBufferBeginInfo b{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        b.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;VkCheck(vkBeginCommandBuffer(command,&b));record(command);VkCheck(vkEndCommandBuffer(command));
        VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO};s.commandBufferCount=1;s.pCommandBuffers=&command;
        VkCheck(vkQueueSubmit(queue,1,&s,fence));VkCheck(vkWaitForFences(device,1,&fence,VK_TRUE,30'000'000'000ull));VkCheck(vkResetFences(device,1,&fence));
    }
    uint32_t MemoryType(uint32_t mask){VkPhysicalDeviceMemoryProperties p;vkGetPhysicalDeviceMemoryProperties(physical,&p);
        for(uint32_t i=0;i<p.memoryTypeCount;++i)if((mask&(1u<<i))&&(p.memoryTypes[i].propertyFlags&(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))return i;
        throw std::runtime_error("No staging memory");}
    std::vector<uint32_t> Download(Simulation& sim,bool image=false,bool field=false){
        VkDeviceSize size=field?sim.GetFieldHalfBytes():sim.GetCellBytes();VkBuffer buffer{};VkDeviceMemory memory{};
        VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};b.size=size;b.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkCheck(vkCreateBuffer(device,&b,nullptr,&buffer));VkMemoryRequirements req;vkGetBufferMemoryRequirements(device,buffer,&req);
        VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};a.allocationSize=req.size;a.memoryTypeIndex=MemoryType(req.memoryTypeBits);
        VkCheck(vkAllocateMemory(device,&a,nullptr,&memory));VkCheck(vkBindBufferMemory(device,buffer,memory,0));
        Execute([&](VkCommandBuffer cmd){
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&barrier,0,nullptr,0,nullptr);
            if(image){VkBufferImageCopy region{};region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};region.imageExtent={sim.GetConfig().width,sim.GetConfig().height,1};
                vkCmdCopyImageToBuffer(cmd,sim.GetImage(),VK_IMAGE_LAYOUT_GENERAL,buffer,1,&region);}
            else{VkBufferCopy copy{field?sim.GetFieldOffset():0,0,size};vkCmdCopyBuffer(cmd,field?sim.GetFieldBuffer():sim.GetCellBuffer(),buffer,1,&copy);}
            barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
        });
        void* mapped;VkCheck(vkMapMemory(device,memory,0,size,0,&mapped));std::vector<uint32_t> result(size/4);std::memcpy(result.data(),mapped,size);
        vkUnmapMemory(device,memory);vkDestroyBuffer(device,buffer,nullptr);vkFreeMemory(device,memory,nullptr);return result;
    }
};
std::array<uint64_t,Simulation::MaterialCount> Histogram(const std::vector<uint32_t>& grid){std::array<uint64_t,Simulation::MaterialCount> h{};for(auto c:grid){Check((c&255u)<Simulation::MaterialCount,"Invalid particle material");++h[c&255u];}return h;}
double MeanY(const std::vector<uint32_t>& grid,uint32_t width,uint32_t type){double sum=0,n=0;for(size_t i=0;i<grid.size();++i)if((grid[i]&255)==type){sum+=i/width;++n;}Check(n>0,"Missing material for motion check");return sum/n;}

int main(int argc,char** argv) try {
    Check(argc>=3,"Usage: powder-test shader-directory output-directory");
    Context context;Simulation::Shaders shaders;
    const char* names[]={"edit","move","color","liquid","field"};
    for(size_t i=0;i<shaders.size();++i){std::ifstream f(std::string(argv[1])+"/"+names[i]+".comp.spv",std::ios::binary|std::ios::ate);Check(bool(f),"Missing shader");auto n=f.tellg();shaders[i].resize(size_t(n)/4);f.seekg(0);f.read(reinterpret_cast<char*>(shaders[i].data()),n);}
    Simulation sim;Check(sim.Init(context.physical,context.device,context.family,{128,96,3},shaders),sim.Error().c_str());
    uint32_t frame=0;
    auto run=[&](uint32_t steps,std::vector<Simulation::Brush> brushes={},Simulation::Reset reset=Simulation::Reset::None){context.Execute([&](auto cmd){sim.Record(cmd,frame++%3,steps,brushes,reset);});};
    run(0,{},Simulation::Reset::Empty);
    auto grid=context.Download(sim);auto h=Histogram(grid);Check(h[3]==2*128+2*94,"Boundary cell count mismatch");Check(h[0]+h[3]==128*96,"Empty reset has particles");
    run(0,{{30,12,80,12,5,Simulation::Sand}});auto before=context.Download(sim);auto beforeH=Histogram(before);double y=MeanY(before,128,1);
    // Use the game's eight local-matching passes per 60Hz tick.
    for(int i=0;i<32;++i)run(8);
    grid=context.Download(sim);Check(Histogram(grid)==beforeH,"Sand cells lost or duplicated");Check(MeanY(grid,128,1)>y+35,"Sand failed to fall");
    run(0,{},Simulation::Reset::Empty);
    run(0,{{15,20,112,20,5,Simulation::Sand},{15,50,112,50,8,Simulation::Water},{15,75,112,75,5,Simulation::Oil}});
    before=context.Download(sim);beforeH=Histogram(before);
    for(int i=0;i<80;++i)run(8);
    grid=context.Download(sim);Check(Histogram(grid)==beforeH,"Mixed materials lost or duplicated");
    Check(MeanY(grid,128,1)>MeanY(grid,128,2),"Sand failed to sink through water");Check(MeanY(grid,128,2)>MeanY(grid,128,4),"Oil failed to float above water");
    for(uint32_t x=0;x<128;++x){Check((grid[x]&255)==3,"Top border modified");Check((grid[95*128+x]&255)==3,"Bottom border modified");}
    for(uint32_t y0=0;y0<96;++y0){Check((grid[y0*128]&255)==3,"Left border modified");Check((grid[y0*128+127]&255)==3,"Right border modified");}
    before=grid;for(int i=0;i<4;++i)run(0);Check(context.Download(sim)==before,"Pause changes particle state");
    run(0,{},Simulation::Reset::Empty);run(0,{{25,50,100,50,5,Simulation::Wood},{25,44,100,44,4,Simulation::Fire}});
    before=context.Download(sim);beforeH=Histogram(before);for(int i=0;i<28;++i)run(8);grid=context.Download(sim);
    Check(Histogram(grid)[6]<beforeH[6],"Fire failed to burn wood");
    run(0,{},Simulation::Reset::Empty);run(0,{{40,50,80,50,7,Simulation::Water},{40,38,80,38,7,Simulation::Fire}});
    for(int i=0;i<4;++i)run(8);Check(Histogram(context.Download(sim))[7]>0,"Water/fire failed to produce steam");
    // Endpoint interpolation fills the complete stroke without disconnected dots.
    run(0,{},Simulation::Reset::Empty);run(0,{{10,25,115,25,2,Simulation::Wall}});grid=context.Download(sim);
    for(uint32_t x=10;x<115;++x)Check((grid[25*128+x]&255)==3,"Continuous brush has a gap");
    Check(!sim.Init(context.physical,context.device,context.family,{127,96,3},shaders),"Odd grid accepted");
    // A shared global vertical partition put every falling grain onto the same
    // row parity after 64 updates. Use an airborne capsule (far from the floor)
    // to distinguish phase locking from legitimate layering in a resting pile.
    Check(sim.Init(context.physical,context.device,context.family,{512,288,3},shaders),sim.Error().c_str());
    frame=0;run(0,{{70,45,440,45,16,Simulation::Sand}},Simulation::Reset::Empty);
    beforeH=Histogram(context.Download(sim));
    double worstParity=0;
    for(int i=0;i<16;++i){
        run(8);grid=context.Download(sim);Check(Histogram(grid)==beforeH,"Local matching loses particles");
        uint64_t rows[2]{};
        for(size_t j=0;j<grid.size();++j)if((grid[j]&255u)==1)++rows[(j/512)&1u];
        const double parity=double(rows[0]>rows[1]?rows[0]-rows[1]:rows[1]-rows[0])/double(rows[0]+rows[1]);
        worstParity=std::max(worstParity,parity);
    }
    Check(worstParity<.12,"Falling particles phase-lock onto alternating rows");
    std::cout<<"PASS: airborne row-parity bias <12%, measured="<<worstParity<<'\n';
    // Row parity alone missed the 0.1.1 column-wide streaks. Remove each row's
    // density gradient and measure whether grains repeat two rows below.
    std::array<double,288> rowMean{};
    for(size_t y0=0;y0<288;++y0)for(size_t x=100;x<410;++x)
        rowMean[y0]+=double((grid[y0*512+x]&255u)==1)/310.;
    double cov=0,varA=0,varB=0;size_t samples=0;
    for(size_t y0=0;y0+2<288;++y0)if(rowMean[y0]>.15 && rowMean[y0]<.85)
        for(size_t x=100;x<410;++x){
            const double a=double((grid[y0*512+x]&255u)==1)-rowMean[y0];
            const double b=double((grid[(y0+2)*512+x]&255u)==1)-rowMean[y0+2];
            cov+=a*b;varA+=a*a;varB+=b*b;++samples;
        }
    Check(samples>1000 && varA>0 && varB>0,"Insufficient airborne correlation samples");
    const double streakCorrelation=cov/std::sqrt(varA*varB);
    Check(streakCorrelation<.15,"Airborne particles form coherent vertical streaks");
    std::cout<<"PASS: vertical streak correlation <0.15, measured="<<streakCorrelation<<'\n';
    std::cout<<"PASS: boundaries, sand fall, conservation, density separation, pause, combustion, steam, continuous brush, config rejection\n";
    // Timestamp numbers on a CPU Vulkan driver are functional diagnostics only.
    std::ofstream csv(std::string(argv[2])+"/timings.csv");csv<<"width,height,capacity,active,allocated_bytes,sim_ms,color_ms\n";
    for(auto dims:std::array<std::array<uint32_t,2>,3>{{{512,288},{1024,576},{2048,1152}}}){
        Check(sim.Init(context.physical,context.device,context.family,{dims[0],dims[1],3},shaders),sim.Error().c_str());
        frame=0;run(0,{},Simulation::Reset::Stress);auto stressBefore=Histogram(context.Download(sim));
        for(int i=0;i<12;++i)run(8);
        auto stressAfter=Histogram(context.Download(sim));Check(stressBefore==stressAfter,"Stress simulation loses particles");
        run(8);const auto s=sim.GetStatistics();
        uint64_t expected=stressAfter[1]+stressAfter[2]+stressAfter[4];Check(s.activeCells==expected,"GPU counter mismatch");
        csv<<dims[0]<<','<<dims[1]<<','<<uint64_t(dims[0])*dims[1]<<','<<s.activeCells<<','<<s.allocatedBytes<<','<<s.simulationMs<<','<<s.colorMs<<'\n';
        std::cout<<"stress="<<dims[0]<<'x'<<dims[1]<<" active="<<s.activeCells<<" sim_ms="<<s.simulationMs<<" color_ms="<<s.colorMs<<'\n';
        if(dims[0]==1024){auto pixels=context.Download(sim,true);std::ofstream image(std::string(argv[2])+"/stress.ppm",std::ios::binary);image<<"P6\n"<<dims[0]<<' '<<dims[1]<<"\n255\n";for(auto pixel:pixels){char rgb[]={char(pixel),char(pixel>>8),char(pixel>>16)};image.write(rgb,3);}}
    }
    std::cout<<"PASS: 0.15M, 0.59M, 2.36M cell stress conservation and asynchronous GPU counts\n";
    return 0;
} catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}
