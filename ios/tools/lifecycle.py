"""One trip to the background and back, judged from the app's log."""
import re

EVENT = re.compile(r'front: (sceneDidEnterBackground|sceneWillEnterForeground) \(guest clock ([\d.]+) s')


def kind(line: str) -> str:
    """A line without its time and its numbers"""
    return re.sub(r'0x[0-9a-f]+|\d+', 'N', line.partition('[red]')[2])


def judge(log: str) -> list[tuple[str, bool]]:
    lines = log.splitlines()
    events = [(i, found[1], float(found[2])) for i, line in enumerate(lines) if (found := EVENT.search(line))]
    left = next((event for event in events if event[1] == 'sceneDidEnterBackground'), None)
    back = next((event for event in events if left and event[0] > left[0] and event[1] == 'sceneWillEnterForeground'), None)
    if not left or not back:
        return [('to the background and back in one log', False)]
    away, after = '\n'.join(lines[left[0]:back[0]]), '\n'.join(lines[back[0]:])
    red_before = {kind(line) for line in lines[:left[0]] if '[red]' in line}
    red_new = [line for line in lines[left[0]:] if '[red]' in line and kind(line) not in red_before]
    return [('graphics suspended while away', 'graphics suspended' in away),
            ('audio paused while away', 'audio paused' in away),
            (f'no game time passed while away ({back[2] - left[2]:.1f} s)', back[2] - left[2] < 1),
            ('graphics resumed', 'graphics resumed' in after),
            ('audio resumed', 'audio resumed' in after and 'still refuses to start' not in after),
            ('no new kind of red line' + ''.join(f'\n    {line}' for line in red_new[:5]), not red_new)]
