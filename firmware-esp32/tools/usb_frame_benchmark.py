"""Measure completed raster submissions, with quiet capture and a later USB dump.

Uses software ROTATE inputs; it never arms or commands the motor. No per-frame
STATUS polling during capture. Trace times are board monotonic microseconds.
"""
import argparse
import json
from pathlib import Path
import time
import serial
from serial.tools import list_ports

MENU_COUNT=8

def percentiles(values):
    values=sorted(values)
    return {f'p{p}':values[min(len(values)-1,(len(values)*p+99)//100-1)] for p in (50,95,99)} | {'max':max(values)}


def run(port, seconds, runs, folder, step_ms=80):
    if not __debug__:
        raise RuntimeError('This diagnostic requires assertions. Run Python without -O.')
    if step_ms not in (40, 80):
        raise ValueError('Use the 80 ms reference or 40 ms fast-rotation workload')
    device=next((p for p in list_ports.comports() if p.device.upper()==port.upper()),None)
    if device is None or (device.vid,device.pid)!=(0x303A,0x1001):
        raise RuntimeError('Select the Espressif USB Serial/JTAG port')
    if folder.exists() and any(folder.iterdir()):
        raise FileExistsError('Choose an empty output directory for each capture')
    folder.mkdir(parents=True,exist_ok=True)
    connection=serial.Serial(port=None,baudrate=115200,timeout=.002)
    connection.port=port; connection.dtr=connection.rts=False; connection.write_timeout=2
    raw=bytearray(); partial=bytearray(); lines=[]; dumped=[]
    def send(command):
        if command not in {'STATUS','BUTTON 0','BUTTON 1','TRACE START','TRACE STOP','TRACE DUMP'}:
            assert command.startswith('ROTATE ') and -8<=int(command.split()[1])<=8
        connection.write((command+'\n').encode())
    def read():
        chunk=connection.read(min(65536,connection.in_waiting or 1))
        raw.extend(chunk); partial.extend(chunk)
        while b'\n' in partial:
            line,_,rest=partial.partition(b'\n'); partial[:]=rest
            decoded=line.decode('utf-8',errors='replace')
            if decoded.startswith('GL30_FRAME '):
                dumped.append(decoded)
            else:
                lines.append(decoded)
    def wait_for(prefix,deadline_seconds=8):
        deadline=time.monotonic()+deadline_seconds
        while time.monotonic()<deadline:
            for i,line in enumerate(lines):
                if line.startswith(prefix): return lines.pop(i)[len(prefix):]
            read()
        raise RuntimeError('Timeout waiting for '+prefix)
    def status():
        send('STATUS'); value=json.loads(wait_for('GL30_STATUS '))
        # R25 also counts CONTROL_QUERY discovery frames while there is no peer.
        # Require the entire acquisition to remain offline, without any lease
        # or motor feedback, and check query cadence separately at each STOP.
        assert not value['motor_armed'] and not value['motor_connected']
        assert not value['motor_menu_valid']
        assert value['motor_rx_fast']==value['motor_rx_haptic']==0
        assert value['motor_rx_errors']==value['motor_tx_errors']==0
        if 'motor_control_ready' in value:
            assert not value['motor_control_ready']
            assert value['motor_state']==value['motor_fault_bits']==0
            assert value['motor_lease_generation']==value['motor_zero_command_nonce']==0
            assert value['motor_feedback_rx_us']==0
            assert value['motor_maintenance_token']==0 and not value['motor_maintenance_ready']
            assert 0<=value['motor_tx']<=value['uptime_ms']//10+2
        else:
            # Firmware predating CONTROL_QUERY must have a silent motor UART.
            assert value['motor_tx']==0
        assert value['target_fps']==60 and value['frame_period_us']==16667
        assert value['metric_schema']==2 and not value['ui']['fault']
        if value['ui']['stopwatch_running'] or value['ui']['phase']!=0:
            raise RuntimeError('Finish the active timer or stopwatch before measuring the menu')
        assert value['frame_errors']==value['touch_errors']==value['input_queue_drops']==0,value
        assert value['ui']['display_error']==0,value
        return value
    def delay(seconds):
        deadline=time.monotonic()+seconds
        while time.monotonic()<deadline: read()
    def click():
        send('BUTTON 1'); delay(.1); send('BUTTON 0'); delay(.5)
    def back():
        for value in (1,0,1,0): send(f'BUTTON {value}'); delay(.08)
        delay(.45)
    results=[]
    for attempt in range(5):
        try:
            connection.open()
            break
        except serial.SerialException:
            if attempt==4: raise
            time.sleep(.45)
    try:
        if hasattr(connection, "set_buffer_size"):
            connection.set_buffer_size(rx_size=262144,tx_size=4096)
        initial=status()
        if initial['ui']['off']: click(); initial=status()
        for _ in range(4):
            if initial['ui']['page']==0: break
            back(); initial=status()
        assert initial['ui']['page']==0
        click(); menu=status(); assert menu['ui']['page']==1
        for run_index in range(runs):
            # A previous trace dump is deliberately outside the measured
            # interval and may receive real touch input. Re-establish the menu
            # before every run instead of assuming post-dump UI state.
            current=status()
            if current['ui']['page']!=1:
                for _ in range(4):
                    if current['ui']['page']==0: break
                    back(); current=status()
                assert current['ui']['page']==0
                click(); current=status(); assert current['ui']['page']==1
            # Warm the complete renderer/DMA path before arming trace capture.
            for _ in range(38): send('ROTATE 1'); delay(.08)
            before=status()
            assert before['ui']['page']==1 and not before['touch_pressed']
            print('Warmup done; tracing',run_index+1,flush=True)
            send('TRACE START')
            start_us=int(wait_for('GL30_TRACE_START '))
            begin=time.monotonic(); next_rotate=begin; total=0; sent=[]
            while time.monotonic()-begin<seconds:
                now=time.monotonic()
                if now>=next_rotate:
                    step=1 if now-begin<seconds/2 else -1
                    send(f'ROTATE {step}'); total+=step
                    sent.append([round(now-begin,6),step]); next_rotate+=step_ms/1000
                read()
            send('TRACE STOP'); stop_us=int(wait_for('GL30_TRACE_STOP '))
            after=status()
            # Validate workload state immediately at capture stop. A long USB
            # trace dump can take many seconds; touch/knob input after STOP is
            # outside the measured interval and must not invalidate the trace.
            assert after['ui']['page']==1, 'A different page invalidates a menu capture'
            assert after['ui']['menu']==(before['ui']['menu']+total)%MENU_COUNT
            assert after['touch_presses']==before['touch_presses'], 'Touch input during capture invalidates this run'
            assert after['uptime_ms']>before['uptime_ms']
            delta=after['motor_tx']-before['motor_tx']
            assert 0<=delta<=(after['uptime_ms']-before['uptime_ms'])//10+2
            print('STOP',run_index+1,after['frames_sent']-before['frames_sent'],'sent, dumping trace',flush=True)
            send('TRACE DUMP')
            header=json.loads(wait_for('GL30_TRACE_HEADER '))
            wait_for('GL30_TRACE_END',300)
            assert b'watchdog' not in raw.lower() and b'task_wdt' not in raw.lower(), 'A watchdog event invalidates this run; see raw.log'
            frames=[json.loads(line[len('GL30_FRAME '):]) for line in dumped if line.startswith('GL30_FRAME ')]
            dumped.clear()
            assert header['overflow']==0 and len(frames)==header['count']>1,header
            assert len({f['id'] for f in frames})==len(frames)
            assert len({f['raster_id'] for f in frames})==len(frames)
            expected_strips=frames[0]['strips']
            assert 1<=expected_strips<=466
            for f in frames:
                assert f['success'] and f['bytes']==466*466*2 and f['strips']==expected_strips,f
                assert f['begin_us']<=f['draw_begin_us']<=f['draw_end_us']<=f['submit_us']<=f['start_us']<=f['dma_done_us']<=f['consumed_us'],f
                assert start_us<=f['submit_us'] and f['dma_done_us']<=stop_us,f
            for a,b in zip(frames,frames[1:]):
                assert a['id']<b['id'] and a['raster_id']<b['raster_id'] and a['dma_done_us']<b['dma_done_us']
            delay(.4); settled=status()
            # settled is diagnostic only: post-STOP human input is not part of
            # the captured workload. The next run, if any, re-establishes menu.
            duration=(stop_us-start_us)/1e6
            intervals=[b['dma_done_us']-a['dma_done_us'] for a,b in zip(frames,frames[1:])]
            blocks=[]
            for block in range(int(duration//10)):
                left=start_us+block*10_000_000; right=left+10_000_000
                blocks.append(sum(left<=f['dma_done_us']<right for f in frames)/10)
            summary={
                'run':run_index+1,'seconds':duration,'step_ms':step_ms,'completed_raster_frames':len(frames),
                # Unique IDs do not prove different pixels when comparison is skipped.
                'pixel_uniqueness_verified':False,
                'metric_schema':after.get('metric_schema',1),
                'frame_interval_ms':after.get('frame_interval_ms'),
                'target_fps':after.get('target_fps'),
                'frame_period_us':after.get('frame_period_us'),
                'frame_deadline_drops_delta':after.get('frame_deadline_drops',0)-before.get('frame_deadline_drops',0),
                'panel_fps':len(frames)/duration,
                'strip_count':expected_strips,
                'interval_fps':(len(frames)-1)*1e6/(frames[-1]['dma_done_us']-frames[0]['dma_done_us']),
                'ten_second_fps':blocks,'completion_interval_us':percentiles(intervals),
                'raster_us':percentiles([f['draw_end_us']-f['draw_begin_us'] for f in frames]),
                'send_wall_us':percentiles([f['dma_done_us']-f['submit_us'] for f in frames]),
                'raster_start_to_dma_us':percentiles([f['dma_done_us']-f['begin_us'] for f in frames]),
                'source_age_at_submit_ms':percentiles([f['submit_us']//1000-f['capture_ms'] for f in frames]),
                'clear_us':percentiles([f['clear_us'] for f in frames]),
                'compare_us':percentiles([f['compare_us'] for f in frames]),
                'copy_us':percentiles([f['copy_us'] for f in frames]),
                'io_submit_us':percentiles([f['io_submit_us'] for f in frames]),
                'wait_us':percentiles([f['wait_us'] for f in frames]),
                'motor_fast_delta':after['motor_rx_fast']-before['motor_rx_fast'],
                'motor_haptic_delta':after['motor_rx_haptic']-before['motor_rx_haptic'],
                'discovery_tx_delta':delta,
                'motor_tx':after['motor_tx'],'input_drops':after['input_queue_drops'],
                'frame_errors':after['frame_errors'],'motor_poll_max_us':after['motor_poll_max_us'],
                'internal_free':after['internal_free'],'psram_free':after['psram_free'],
                'stack_free':after['stack_free'],
                'display_stack_free':after['display_stack_free'],
                'dma_largest_free':after['dma_largest_free'],
            }
            if after.get('metric_schema',1)>=2:
                for metric in ('copy_submit_us','copy_wait_us','copy_span_us'):
                    summary[metric]=percentiles([f[metric] for f in frames])
                summary['copy_worker_submit_plus_wait_us']=percentiles([
                    f['copy_submit_us']+f['copy_wait_us'] for f in frames])
                summary['compare_calls_delta']=after['compare_calls']-before['compare_calls']
                summary['skipped_compares_delta']=after['skipped_compares']-before['skipped_compares']
            result=dict(summary=summary,trace_header=header,before=before,after=after,
                        settled=settled,host_rotate_events=sent,frames=frames)
            (folder/f'run-{run_index+1}.json').write_text(json.dumps(result,indent=2),encoding='utf-8')
            results.append(summary)
            (folder/'summary.json').write_text(json.dumps(results,indent=2),encoding='utf-8')
            print(json.dumps({k:summary[k] for k in ['run','panel_fps','ten_second_fps','completion_interval_us','frame_deadline_drops_delta','raster_us','send_wall_us']},ensure_ascii=False),flush=True)
        # Cleanup is outside the measured interval. Post-dump real touch input
        # may have opened an app/settings page, so unwind deterministically
        # instead of assuming one BACK always reaches Home.
        final=status()
        for _ in range(4):
            if final['ui']['page']==0: break
            back(); final=status()
        assert final['ui']['page']==0, final['ui']
        (folder/'final.json').write_text(json.dumps(final,indent=2),encoding='utf-8')
    finally:
        connection.close(); (folder/'raw.log').write_bytes(raw)
        (folder/'summary.json').write_text(json.dumps(results,indent=2),encoding='utf-8')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port',required=True)
    parser.add_argument('--seconds',type=float,default=60)
    parser.add_argument('--runs',type=int,default=3)
    parser.add_argument('--step-ms',type=int,choices=(40,80),default=80)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    if not 10<=args.seconds<=60: parser.error('Use 10..60 seconds per capture')
    if not 1<=args.runs<=3: parser.error('Use 1..3 independent captures')
    run(args.port,args.seconds,args.runs,args.output,args.step_ms)
