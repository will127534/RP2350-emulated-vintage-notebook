"""Minimal reader for KiCad s-expression netlists (kicad-cli sch export netlist).

    nl = Netlist(path)
    nl.comps   {ref: {'value': str, 'footprint': str, 'fields': {...}}}
    nl.nets    {net_name: [(ref, pin, pinfunction), ...]}
    nl.pin_net {(ref, pin): net_name}
"""
import re

_TOK = re.compile(r'\(|\)|"(?:[^"\\]|\\.)*"|[^\s()]+')


def _parse(text):
    tok = _TOK.findall(text)
    stack = [[]]
    for t in tok:
        if t == '(':
            stack.append([])
        elif t == ')':
            done = stack.pop()
            stack[-1].append(done)
        else:
            if t.startswith('"'):
                t = t[1:-1].replace('\\"', '"').replace('\\\\', '\\')
            stack[-1].append(t)
    return stack[0][0]


def _kids(node, name):
    return [k for k in node if isinstance(k, list) and k and k[0] == name]


def _val(node, name, default=''):
    k = _kids(node, name)
    return k[0][1] if k and len(k[0]) > 1 else default


class Netlist:
    def __init__(self, path):
        root = _parse(open(path, encoding='utf-8').read())
        self.path = path
        self.comps = {}
        for c in _kids(_kids(root, 'components')[0], 'comp'):
            fields = {}
            for fs in _kids(c, 'fields'):
                for f in _kids(fs, 'field'):
                    name = _val(f, 'name')
                    fields[name] = f[-1] if isinstance(f[-1], str) else ''
            self.comps[_val(c, 'ref')] = {'value': _val(c, 'value'), 'footprint': _val(c, 'footprint'),
                                          'fields': fields}
        self.nets = {}
        self.pin_net = {}
        for n in _kids(_kids(root, 'nets')[0], 'net'):
            name = _val(n, 'name')
            nodes = []
            for nd in _kids(n, 'node'):
                ref, pin, fn = _val(nd, 'ref'), _val(nd, 'pin'), _val(nd, 'pinfunction')
                nodes.append((ref, pin, fn))
                self.pin_net[(ref, pin)] = name
            self.nets[name] = nodes

    def pins_of(self, ref):
        return {pin: net for (r, pin), net in self.pin_net.items() if r == ref}
