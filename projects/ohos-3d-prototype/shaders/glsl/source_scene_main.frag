#version 450
#extension GL_GOOGLE_include_directive : require
// Generated from original main.source; do not hand edit scene constants.
#define SOURCE_WATER_BOUNDS vec4(0.0,0.0,64.0,64.0)
#define SOURCE_WATER_PARAMETERS vec4(-2.6,64.0,0.08,2.0)
#define SOURCE_WATER_COLOR vec4(0.035,0.18,0.22,0.0)
#define SOURCE_PORTAL_COUNT 3
#define SOURCE_SAVE_COUNT 1
vec4 SourcePortalPosition(int index);
vec4 SourcePortalColor(int index);
vec4 SourceSavePosition(int index);
#define SOURCE_STATIC_WATER 0
#define SOURCE_WATER_HEIGHT SOURCE_WATER_PARAMETERS.x
#define SOURCE_WATER_HALF_SIZE SOURCE_WATER_PARAMETERS.y
#define SOURCE_WATER_ROUGHNESS SOURCE_WATER_PARAMETERS.z
#define SOURCE_WATER_MODE SOURCE_WATER_PARAMETERS.w
#include "source_scene.glsl"
vec4 SourcePortalPosition(int index){switch(index){case 0:return vec4(-5.0,0.46,-5.0,0.0);case 1:return vec4(5.0,0.46,-5.0,0.0);case 2:return vec4(0.0,0.46,-5.0,0.0);default:return vec4(0.);}}
vec4 SourcePortalColor(int index){switch(index){case 0:return vec4(0.08,0.85,0.4,0.32);case 1:return vec4(0.03,0.48,1.0,0.32);case 2:return vec4(1.0,0.35,0.05,0.32);default:return vec4(0.);}}
vec4 SourceSavePosition(int index){switch(index){case 0:return vec4(-3.0,-0.96,3.0,0.0);default:return vec4(0.);}}
