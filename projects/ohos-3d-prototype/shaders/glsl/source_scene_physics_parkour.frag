#version 450
#extension GL_GOOGLE_include_directive : require
// Generated from original physics_parkour.source; do not hand edit scene constants.
#define SOURCE_WATER_BOUNDS vec4(0.0,-71.7,3.2,5.0)
#define SOURCE_WATER_PARAMETERS vec4(11.8,5.0,0.08,1.0)
#define SOURCE_WATER_COLOR vec4(0.035,0.2,0.25,0.0)
#define SOURCE_PORTAL_COUNT 2
#define SOURCE_SAVE_COUNT 7
vec4 SourcePortalPosition(int index);
vec4 SourcePortalColor(int index);
vec4 SourceSavePosition(int index);
#define SOURCE_STATIC_WATER 1
#define SOURCE_WATER_HEIGHT SOURCE_WATER_PARAMETERS.x
#define SOURCE_WATER_HALF_SIZE SOURCE_WATER_PARAMETERS.y
#define SOURCE_WATER_ROUGHNESS SOURCE_WATER_PARAMETERS.z
#define SOURCE_WATER_MODE SOURCE_WATER_PARAMETERS.w
#include "source_scene.glsl"
vec4 SourcePortalPosition(int index){switch(index){case 0:return vec4(0.0,7.42,1.4,0.0);case 1:return vec4(0.0,13.72,-82.3,0.0);default:return vec4(0.);}}
vec4 SourcePortalColor(int index){switch(index){case 0:return vec4(0.35,0.18,1.0,0.32);case 1:return vec4(0.35,0.18,1.0,0.32);default:return vec4(0.);}}
vec4 SourceSavePosition(int index){switch(index){case 0:return vec4(-1.0,6.0,0.0,0.0);case 1:return vec4(-1.0,7.0,-15.05,0.0);case 2:return vec4(-1.0,7.3,-26.5,0.0);case 3:return vec4(-1.0,8.3,-41.1,0.0);case 4:return vec4(-1.0,12.3,-59.4,0.0);case 5:return vec4(-1.0,12.3,-63.9,0.0);case 6:return vec4(-1.0,12.3,-81.3,0.0);default:return vec4(0.);}}
