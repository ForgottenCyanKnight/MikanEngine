#!/usr/bin/env python3
"""Compare two Linux game bundles using real rendered frame telemetry.

Both variants use fresh processes and a shared, warmed shader/OS file cache.
Run this after all builds finish, without competing compiler jobs. No host-wide
cache flushing or CPU frequency changes are performed.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import statistics
import signal
import subprocess
import time


def percentile(values, fraction):
    values=sorted(values);at=(len(values)-1)*fraction
    lo=int(at);hi=min(lo+1,len(values)-1)
    return values[lo]+(values[hi]-values[lo])*(at-lo)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--plain',type=Path,required=True);p.add_argument('--encrypted',type=Path,required=True)
    p.add_argument('--loose',type=Path,help='Optional pre-container loose-resource baseline')
    p.add_argument('--output',type=Path,required=True);p.add_argument('--runs',type=int,default=5)
    p.add_argument('--frames',type=int,default=300);p.add_argument('--warmup',type=int,default=60)
    p.add_argument('--env',action='append',default=[],help='Extra KEY=VALUE; {run} expands to the run directory')
    p.add_argument('--cpu-count',type=int,default=4)
    a=p.parse_args();a.output=a.output.resolve();a.output.mkdir(parents=True,exist_ok=True)
    if a.frames<=a.warmup or a.warmup<31 or a.runs<1:raise ValueError('Use at least 32 warmup frames and one measured frame')
    roots={'plain':a.plain.resolve(),'encrypted':a.encrypted.resolve()}
    if a.loose:roots={'loose':a.loose.resolve(),**roots}
    cpus=sorted(os.sched_getaffinity(0))[:a.cpu_count]
    base_env=os.environ.copy();base_env.update({'LP_NUM_THREADS':str(max(1,len(cpus)-1)),
        'MESA_SHADER_CACHE_DIR':str(a.output/'shader-cache'),'MESA_VK_WSI_PRESENT_MODE':'immediate'})
    if base_env.get('MIKAN_LAVAPIPE_ICD'):base_env['VK_ICD_FILENAMES']=base_env['MIKAN_LAVAPIPE_ICD']
    read_fd,write_fd=os.pipe()
    xvfb=subprocess.Popen(['Xvfb','-displayfd',str(write_fd),'-screen','0','1280x720x24','-nolisten','tcp'],pass_fds=(write_fd,),stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    os.close(write_fd)
    with os.fdopen(read_fd) as ready:base_env['DISPLAY']=':'+ready.readline().strip()
    def run(mode,index,warm=False):
        run_dir=a.output/(('warm-' if warm else '')+mode+'-'+str(index));run_dir.mkdir(exist_ok=True)
        telemetry=run_dir/'runtime.json';snapshot=run_dir/'frame.png';env=base_env.copy()
        env['MIKAN_RUNTIME_BENCHMARK']=str(telemetry)
        for extra in a.env:
            key,value=extra.split('=',1);env[key]=value.replace('{run}',str(run_dir)).replace('{mode}',mode).replace('{index}',str(index))
        root=roots[mode]
        command=['taskset','-c',','.join(map(str,cpus)),
            str(root/'MikanEngine'),'--project',str(root/'projects/game'),'--headless','--no-editor',
            '--frames',str(a.frames),'--fixed-dt','0.016666667','--screenshot-frame','30','--screenshot-path',str(snapshot)]
        with (run_dir/'engine.log').open('w') as log:
            start=time.monotonic_ns()
            process=subprocess.Popen(command,cwd=root,env=env,stdout=log,stderr=subprocess.STDOUT)
            def timed_out(signum,frame):
                process.kill();raise TimeoutError('Game exceeded benchmark time limit')
            previous=signal.signal(signal.SIGALRM,timed_out);signal.alarm(180)
            try:
                _,status,usage=os.wait4(process.pid,0)
                process.returncode=os.waitstatus_to_exitcode(status)
            finally:
                signal.alarm(0);signal.signal(signal.SIGALRM,previous)
                if process.returncode is None:process.wait(timeout=10)
        if process.returncode or not telemetry.exists():raise RuntimeError('Game failed; inspect '+str(run_dir/'engine.log'))
        (run_dir/'rss-kib.txt').write_text(str(usage.ru_maxrss)+'\n')
        data=json.loads(telemetry.read_text());frames=data['frameMs'][a.warmup:]
        if len(frames)<a.frames-a.warmup:raise ValueError('Incomplete rendered-frame sample')
        launch_ms=(data['firstPresentMonotonicNs']-start)/1e6
        if launch_ms<=0:raise ValueError('Incompatible monotonic clock source')
        row={'mode':mode,'run':index,'startupMs':launch_ms,'frameMeanMs':statistics.mean(frames),
            'frameMedianMs':statistics.median(frames),'frameP95Ms':percentile(frames,.95),'frameP99Ms':percentile(frames,.99),
            'fps':1000/statistics.mean(frames),'updateMedianMs':statistics.median(data['updateMs'][a.warmup:]),
            'peakRssKiB':int((run_dir/'rss-kib.txt').read_text().strip()),'assetIO':data['assetIO'],
            'frameSha256':hashlib.sha256(snapshot.read_bytes()).hexdigest(),'directory':str(run_dir)}
        print(json.dumps(row),flush=True);return row
    try:
        for mode in roots:run(mode,0,True)
        rows=[]
        for i in range(a.runs):
            order=list(roots)
            order=order[i%len(order):]+order[:i%len(order)]
            if i%2:order.reverse()
            for mode in order:rows.append(run(mode,i+1))
        summary={}
        for mode in roots:
            selected=[r for r in rows if r['mode']==mode]
            summary[mode]={key:statistics.median(r[key] for r in selected) for key in
                ('startupMs','frameMeanMs','frameMedianMs','frameP95Ms','frameP99Ms','fps','updateMedianMs','peakRssKiB')}
            summary[mode]['startupRangeMs']=[min(r['startupMs'] for r in selected),max(r['startupMs'] for r in selected)]
        differences={key:(summary['encrypted'][key]/summary['plain'][key]-1)*100 for key in
            ('startupMs','frameMeanMs','frameP95Ms','fps','peakRssKiB')}
        report={'method':'Fresh processes; warmed filesystem/shader caches; alternating order; software Vulkan when MIKAN_LAVAPIPE_ICD is set',
            'cpuAffinity':cpus,'framesPerRun':a.frames,'warmupFrames':a.warmup,'runsPerMode':a.runs,
            'summary':summary,'changePercent':differences,'allFramePngHashesEqual':len({r['frameSha256'] for r in rows})==1,'runs':rows}
        if a.loose:report['vsLooseChangePercent']={key:(summary['encrypted'][key]/summary['loose'][key]-1)*100 for key in
            ('startupMs','frameMeanMs','frameP95Ms','fps','peakRssKiB')}
        (a.output/'report.json').write_text(json.dumps(report,indent=2)+'\n')
        print(json.dumps({'summary':summary,'changePercent':differences},indent=2))
    finally:
        xvfb.terminate();xvfb.wait(timeout=10)


if __name__=='__main__':main()
