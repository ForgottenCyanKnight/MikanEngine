#version 450
#extension GL_GOOGLE_include_directive : require
// Generated from original editor.source; do not hand edit scene constants.
vec4 SourceWaterBounds();
#define SOURCE_WATER_BOUNDS SourceWaterBounds()
vec4 SourceWaterParameters();
#define SOURCE_WATER_PARAMETERS SourceWaterParameters()
vec4 SourceWaterColor();
#define SOURCE_WATER_COLOR SourceWaterColor()
int SourcePortalCount();
#define SOURCE_PORTAL_COUNT SourcePortalCount()
int SourceSaveCount();
#define SOURCE_SAVE_COUNT SourceSaveCount()
vec4 SourcePortalPosition(int index);
vec4 SourcePortalColor(int index);
vec4 SourceSavePosition(int index);
#define SOURCE_STATIC_WATER -1
#define SOURCE_WATER_HEIGHT SOURCE_WATER_PARAMETERS.x
#define SOURCE_WATER_HALF_SIZE SOURCE_WATER_PARAMETERS.y
#define SOURCE_WATER_ROUGHNESS SOURCE_WATER_PARAMETERS.z
#define SOURCE_WATER_MODE SOURCE_WATER_PARAMETERS.w
#include "source_scene.glsl"
vec4 SourceWaterBounds(){switch(clamp(int(pc.parameters[2].x),0,6)){case 0:return vec4(0.0,0.0,64.0,64.0);case 1:return vec4(0.0,0.0,64.0,64.0);case 2:return vec4(0.0,0.0,64.0,64.0);case 3:return vec4(0.0,-71.7,3.2,5.0);case 4:return vec4(0.0,0.0,64.0,64.0);case 5:return vec4(0.0,0.0,64.0,64.0);case 6:return vec4(0.0,0.0,64.0,64.0);default:return vec4(0.0,0.0,64.0,64.0);}}
vec4 SourceWaterParameters(){switch(clamp(int(pc.parameters[2].x),0,6)){case 0:return vec4(-2.6,64.0,0.08,2.0);case 1:return vec4(-2.6,64.0,0.08,2.0);case 2:return vec4(-2.6,64.0,0.08,2.0);case 3:return vec4(11.8,5.0,0.08,1.0);case 4:return vec4(-2.6,64.0,0.08,2.0);case 5:return vec4(-2.6,64.0,0.08,2.0);case 6:return vec4(-2.6,64.0,0.08,2.0);default:return vec4(-2.6,64.0,0.08,2.0);}}
vec4 SourceWaterColor(){switch(clamp(int(pc.parameters[2].x),0,6)){case 0:return vec4(0.035,0.18,0.22,0.0);case 1:return vec4(0.035,0.18,0.22,0.0);case 2:return vec4(0.035,0.18,0.22,0.0);case 3:return vec4(0.035,0.2,0.25,0.0);case 4:return vec4(0.035,0.18,0.22,0.0);case 5:return vec4(0.035,0.18,0.22,0.0);case 6:return vec4(0.035,0.18,0.22,1.0);default:return vec4(0.035,0.18,0.22,1.0);}}
int SourcePortalCount(){switch(clamp(int(pc.parameters[2].x),0,6)){case 0:return 3;case 1:return 1;case 2:return 2;case 3:return 2;case 4:return 2;case 5:return 1;case 6:return 0;default:return 0;}}
int SourceSaveCount(){switch(clamp(int(pc.parameters[2].x),0,6)){case 0:return 1;case 1:return 0;case 2:return 0;case 3:return 7;case 4:return 0;case 5:return 1;case 6:return 0;default:return 0;}}
vec4 SourcePortalPosition(int index){switch((clamp(int(pc.parameters[2].x),0,6))*32+index){case 0:return vec4(-5.0,0.46,-5.0,0.0);case 1:return vec4(5.0,0.46,-5.0,0.0);case 2:return vec4(0.0,0.46,-5.0,0.0);case 32:return vec4(-8.0,0.46,8.0,0.0);case 64:return vec4(0.0,7.42,1.4,0.0);case 65:return vec4(0.0,10.32,-45.5,0.0);case 96:return vec4(0.0,7.42,1.4,0.0);case 97:return vec4(0.0,13.72,-82.3,0.0);case 128:return vec4(-1.7,1.42,7.0,0.0);case 129:return vec4(0.0,5.42,-13.5,0.0);case 160:return vec4(0.0,0.6457,3.0,0.0);default:return vec4(0.);}}
vec4 SourcePortalColor(int index){switch((clamp(int(pc.parameters[2].x),0,6))*32+index){case 0:return vec4(0.08,0.85,0.4,0.32);case 1:return vec4(0.03,0.48,1.0,0.32);case 2:return vec4(1.0,0.35,0.05,0.32);case 32:return vec4(0.7,0.3,1.0,0.32);case 64:return vec4(0.35,0.18,1.0,0.32);case 65:return vec4(0.35,0.18,1.0,0.32);case 96:return vec4(0.35,0.18,1.0,0.32);case 97:return vec4(0.35,0.18,1.0,0.32);case 128:return vec4(0.35,0.18,1.0,0.32);case 129:return vec4(0.35,0.18,1.0,0.32);case 160:return vec4(0.35,0.18,1.0,0.32);default:return vec4(0.);}}
vec4 SourceSavePosition(int index){switch((clamp(int(pc.parameters[2].x),0,6))*32+index){case 0:return vec4(-3.0,-0.96,3.0,0.0);case 96:return vec4(-1.0,6.0,0.0,0.0);case 97:return vec4(-1.0,7.0,-15.05,0.0);case 98:return vec4(-1.0,7.3,-26.5,0.0);case 99:return vec4(-1.0,8.3,-41.1,0.0);case 100:return vec4(-1.0,12.3,-59.4,0.0);case 101:return vec4(-1.0,12.3,-63.9,0.0);case 102:return vec4(-1.0,12.3,-81.3,0.0);case 160:return vec4(0.0,-0.7555,0.0,0.0);default:return vec4(0.);}}
