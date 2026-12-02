// Reuse the headless Vulkan fixture; exercise only observable material/field
// behavior of the production shaders, rather than a duplicate CPU solver.
#define main BasicPowderTestsMain
#include "GpuPowderVulkanTests.cpp"
#undef main
#include <bit>
#include <filesystem>

int main(int argc,char** argv) try {
    Check(argc==3,"Usage: field-test shader-directory output-directory");
    Context context;Simulation sim;Simulation::Shaders shaders;
    const char* names[]={"edit","move","color","liquid","field"};
    for(size_t i=0;i<shaders.size();++i){std::ifstream f(std::string(argv[1])+"/"+names[i]+".comp.spv",std::ios::binary|std::ios::ate);Check(bool(f),"Missing shader");auto n=f.tellg();shaders[i].resize(size_t(n)/4);f.seekg(0);f.read((char*)shaders[i].data(),n);}
    Check(sim.Init(context.physical,context.device,context.family,{128,96,3},shaders),sim.Error().c_str());
    uint32_t frame=0;
    auto run=[&](uint32_t steps=8,std::vector<Simulation::Brush> b={},Simulation::Reset reset=Simulation::Reset::None){context.Execute([&](auto cmd){sim.Record(cmd,frame++%3,steps,b,reset);});};
    auto ticks=[&](int count){for(int i=0;i<count;++i)run();};
    auto save=[&](const std::string& name){auto pixels=context.Download(sim,true);std::ofstream f(std::string(argv[2])+"/"+name+".ppm",std::ios::binary);f<<"P6\n"<<sim.GetConfig().width<<' '<<sim.GetConfig().height<<"\n255\n";for(auto p:pixels){char rgb[]={char(p),char(p>>8),char(p>>16)};f.write(rgb,3);}};
    run(0,{},Simulation::Reset::Basin);auto initial=context.Download(sim);auto counts=Histogram(initial);save("basin-before");
    ticks(240);auto leveled=context.Download(sim);Check(Histogram(leveled)==counts,"Leveling lost material");
    auto depth=[&](const auto& grid,int start,int end){double n=0;for(int y=0;y<96;++y)for(int x=start;x<end;++x)n+=(grid[y*128+x]&255u)==Simulation::Water;return n/(end-start);};
    const double oldDifference=std::abs(depth(initial,16,56)-depth(initial,72,112));
    const double difference=std::abs(depth(leveled,16,56)-depth(leveled,72,112));
    std::cout<<"basin depth difference before="<<oldDifference<<" after="<<difference<<'\n';
    Check(difference<4 && difference<oldDifference*.15,"Water fails to level in a closed basin");save("basin-after");
    run(0,{{64,1,64,94,2,Simulation::Wall}},Simulation::Reset::Basin);ticks(80);
    Check(depth(context.Download(sim),68,112)==0,"Water crossed a solid dividing wall");
    std::cout<<"PASS: water leveling, conservation and impermeable wall\n";
    Simulation::Environment environment;environment.force=Simulation::Force::Vortex;
    environment.x=64;environment.y=48;environment.radius=42;environment.strength=7;environment.showFlow=true;
    sim.SetEnvironment(environment);run(0,{},Simulation::Reset::Empty);ticks(16);
    auto field=context.Download(sim,false,true);double circulation=0,energy=0;
    for(uint32_t y=0;y<sim.GetFieldHeight();++y)for(uint32_t x=0;x<sim.GetFieldWidth();++x){
        const size_t i=(y*sim.GetFieldWidth()+x)*8;const float vx=std::bit_cast<float>(field[i]),vy=std::bit_cast<float>(field[i+1]);
        Check(std::isfinite(vx)&&std::isfinite(vy)&&std::abs(vx)<=12.001&&std::abs(vy)<=12.001,"Invalid wind field velocity");
        circulation+=(x*8.+4-64)*vy-(y*8.+4-48)*vx;energy+=vx*vx+vy*vy;
    }
    Check(circulation>100 && energy>1,"Vortex does not create rotating air velocity");
    environment.force=Simulation::Force::None;environment.showFlow=false;sim.SetEnvironment(environment);ticks(100);
    field=context.Download(sim,false,true);double decayed=0;
    for(size_t i=0;i<field.size();i+=8){float x=std::bit_cast<float>(field[i]),y=std::bit_cast<float>(field[i+1]);decayed+=x*x+y*y;}
    Check(decayed<energy*.1,"Wind does not dissipate after releasing force");
    std::cout<<"PASS: finite vortex field, positive circulation and release decay\n";
    auto radial=[&](Simulation::Force force,Simulation::Material particle=Simulation::Smoke){
        environment={};environment.force=force;environment.x=64;environment.y=48;environment.radius=64;environment.strength=10;
        sim.SetEnvironment(environment);run(0,{{42,48,42,48,3,particle},{86,48,86,48,3,particle},{64,26,64,26,3,particle},{64,70,64,70,3,particle}},Simulation::Reset::Empty);
        auto averageRadius=[&](){auto grid=context.Download(sim);double sum=0,n=0;for(size_t i=0;i<grid.size();++i)if((grid[i]&255u)==particle){sum+=std::hypot(double(i%128)-64,double(i/128)-48);++n;}Check(n>0,"Missing force test particles");return sum/n;};
        double before=averageRadius();ticks(16);double after=averageRadius();std::cout<<"force="<<uint32_t(force)<<" radius before="<<before<<" after="<<after<<'\n';return after-before;
    };
    Check(radial(Simulation::Force::Attract)<-3,"Attraction does not pull particles inward");
    Check(radial(Simulation::Force::Repel)>3,"Repulsion does not push particles outward");
    Check(radial(Simulation::Force::Attract,Simulation::Sand)<-2,"Attraction does not pull heavy grains inward");
    auto windDrift=[&](float wind){
        environment={};environment.windX=wind;sim.SetEnvironment(environment);
        run(0,{{45,20,65,20,4,Simulation::Sand}},Simulation::Reset::Empty);ticks(20);
        auto grid=context.Download(sim);double sum=0,n=0;for(size_t i=0;i<grid.size();++i)if((grid[i]&255u)==Simulation::Sand){sum+=i%128;++n;}
        Check(n>0,"Missing wind-coupling particles");return sum/n;
    };
    const double windLeft=windDrift(-4),windRight=windDrift(4);
    std::cout<<"wind particle centroid left="<<windLeft<<" right="<<windRight<<'\n';
    Check(windRight-windLeft>5,"Wind field does not advect particles in its direction");
    environment={};sim.SetEnvironment(environment);
    run(0,{{30,70,98,70,5,Simulation::Metal},{30,60,98,60,6,Simulation::Acid}},Simulation::Reset::Empty);
    auto metal=Histogram(context.Download(sim))[Simulation::Metal];ticks(20);auto after=Histogram(context.Download(sim));
    Check(after[Simulation::Metal]<metal && after[Simulation::Water]>0,"Acid failed to corrode metal");
    run(0,{{40,68,90,68,6,Simulation::Water},{40,56,90,56,6,Simulation::Lava}},Simulation::Reset::Empty);ticks(12);after=Histogram(context.Download(sim));
    Check(after[Simulation::Glass]>0 && after[Simulation::Steam]>0,"Lava and water failed to create glass and steam");
    run(0,{{30,74,98,74,3,Simulation::Seed},{30,68,98,68,4,Simulation::Water}},Simulation::Reset::Empty);ticks(16);
    Check(Histogram(context.Download(sim))[Simulation::Plant]>0,"Watered seeds did not grow");
    run(0,{{40,65,90,65,5,Simulation::Ice},{40,54,90,54,6,Simulation::Fire}},Simulation::Reset::Empty);auto ice=Histogram(context.Download(sim))[Simulation::Ice];ticks(16);after=Histogram(context.Download(sim));
    Check(after[Simulation::Ice]<ice && after[Simulation::Water]+after[Simulation::Steam]>0,"Fire failed to melt ice");
    std::cout<<"PASS: attraction, repulsion, acid/metal, lava/water, seed growth, ice melting\n";
    environment={};sim.SetEnvironment(environment);
    Check(sim.Init(context.physical,context.device,context.family,{512,288,3},shaders),sim.Error().c_str());frame=0;
    run(0,{},Simulation::Reset::Basin);const auto defaultBefore=Histogram(context.Download(sim));save("basin-default-before");
    ticks(480);auto defaultGrid=context.Download(sim);Check(Histogram(defaultGrid)==defaultBefore,"Default basin loses water");
    auto defaultDepth=[&](int start,int end){double sum=0;for(int y=0;y<288;++y)for(int x=start;x<end;++x)sum+=(defaultGrid[y*512+x]&255u)==Simulation::Water;return sum/(end-start);};
    const double defaultDifference=std::abs(defaultDepth(60,210)-defaultDepth(290,440));
    std::cout<<"default 512x288 basin depth difference after 480 ticks="<<defaultDifference<<'\n';
    Check(defaultDifference<4,"Default-resolution basin levels too slowly");save("basin-default-after");
    double surfaceSum=0,surfaceSquare=0;int surfaceLow=288,surfaceHigh=0;
    for(int x=60;x<452;++x){
        int top=-1;for(int y=0;y<288;++y)if((defaultGrid[y*512+x]&255u)==Simulation::Water){top=y;break;}
        Check(top>=0,"Default basin still has dry interior columns");
        surfaceSum+=top;surfaceSquare+=top*top;surfaceLow=std::min(surfaceLow,top);surfaceHigh=std::max(surfaceHigh,top);
    }
    const double surfaceMean=surfaceSum/392.,surfaceStd=std::sqrt(surfaceSquare/392.-surfaceMean*surfaceMean);
    std::cout<<"default whole-surface std="<<surfaceStd<<" height span="<<surfaceHigh-surfaceLow<<'\n';
    Check(surfaceStd<1.5 && surfaceHigh-surfaceLow<=6,"Default water retains large standing surface waves");
    // At a fixed physical state, liquid coverage must interpolate linearly
    // between the previous and current images, without changing particle mass.
    run(0,{},Simulation::Reset::Basin);run(8);
    auto interpolationState=context.Download(sim);
    environment.interpolation=0;sim.SetEnvironment(environment);run(0);auto oldImage=context.Download(sim,true);
    environment.interpolation=1;sim.SetEnvironment(environment);run(0);auto newImage=context.Download(sim,true);
    environment.interpolation=.5f;sim.SetEnvironment(environment);run(0);auto halfImage=context.Download(sim,true);
    size_t changedPixels=0;
    for(size_t i=0;i<halfImage.size();++i){
        changedPixels+=oldImage[i]!=newImage[i];
        for(int shift=0;shift<24;shift+=8){
            int a=(oldImage[i]>>shift)&255,b=(newImage[i]>>shift)&255,c=(halfImage[i]>>shift)&255;
            Check(std::abs(2*c-a-b)<=2,"Liquid display interpolation is discontinuous");
        }
    }
    Check(changedPixels>10,"Interpolation fixture has no moving liquid");
    Check(context.Download(sim)==interpolationState,"Display interpolation changes physics");
    run(0);Check(sim.GetStatistics().dispatches==0,"Unchanged paused frame dispatches work");
    std::cout<<"PASS: previous/current liquid coverage interpolation and idle reuse\n";
    environment={};
    Check(sim.Init(context.physical,context.device,context.family,{128,96,3},shaders),sim.Error().c_str());frame=0;
    environment.showFlow=true;environment.force=Simulation::Force::Vortex;environment.x=64;environment.y=48;environment.radius=45;environment.strength=7;sim.SetEnvironment(environment);
    run(0,{},Simulation::Reset::Reactions);ticks(20);save("reactions");
    std::cout<<"ALL FIELD TESTS PASSED\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
