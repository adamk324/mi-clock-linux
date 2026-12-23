"""Read, change and write flattened device trees (just enough for this project)."""
import struct

BEGIN, END, PROP, NOP, FINISH = 1, 2, 3, 4, 9


class Node:
    def __init__(self, name=""):
        self.name, self.props, self.children = name, {}, []

    def child(self, name, create=False):
        for c in self.children:
            if c.name == name:
                return c
        if not create:
            raise KeyError(name)
        self.children.append(Node(name))
        return self.children[-1]


def parse(blob):
    magic, total, off_struct, off_strings = struct.unpack_from(">4I", blob)
    if magic != 0xD00DFEED or total > len(blob):
        raise ValueError("not a device tree")
    pos, stack, root = off_struct, [], None

    def cstr(o):
        return blob[o:blob.index(b"\0", o)].decode()

    while True:
        token, = struct.unpack_from(">I", blob, pos)
        pos += 4
        if token == BEGIN:
            node = Node(cstr(pos))
            pos += (len(node.name) + 4) & ~3
            if stack:
                stack[-1].children.append(node)
            else:
                root = node
            stack.append(node)
        elif token == END:
            stack.pop()
        elif token == PROP:
            size, name = struct.unpack_from(">2I", blob, pos)
            stack[-1].props[cstr(off_strings + name)] = blob[pos + 8:pos + 8 + size]
            pos += 8 + ((size + 3) & ~3)
        elif token == FINISH:
            return root
        elif token != NOP:
            raise ValueError(f"bad token {token}")


def build(root):
    body, strings, offsets = bytearray(), bytearray(), {}

    def pad():
        body.extend(b"\0" * (-len(body) % 4))

    def emit(node):
        body.extend(struct.pack(">I", BEGIN) + node.name.encode() + b"\0")
        pad()
        for name, value in node.props.items():
            if name not in offsets:
                offsets[name] = len(strings)
                strings.extend(name.encode() + b"\0")
            body.extend(struct.pack(">3I", PROP, len(value), offsets[name]) + value)
            pad()
        for c in node.children:
            emit(c)
        body.extend(struct.pack(">I", END))

    emit(root)
    body.extend(struct.pack(">I", FINISH))
    off_struct = 40 + 16                        # header, empty reservation map
    off_strings = off_struct + len(body)
    total = off_strings + len(strings)
    head = struct.pack(">10I", 0xD00DFEED, total, off_struct, off_strings, 40,
                       17, 16, 0, len(strings), len(body))
    return head + b"\0" * 16 + bytes(body) + bytes(strings)
