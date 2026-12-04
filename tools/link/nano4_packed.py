"""Original bounded Nano embedded-runtime compression; no device operations."""
from collections import defaultdict, deque

LIMIT = 0xffb0
FORMAT = 'linnet-lz1'


def unpack(source, expanded):
    if not isinstance(source, bytes) or type(expanded) is not int or not 1 <= len(source) <= LIMIT or not 1 <= expanded <= LIMIT:
        raise ValueError('Invalid packed runtime extents')
    output = bytearray()
    cursor = 0
    while len(output) < expanded:
        if cursor >= len(source):
            raise ValueError('Truncated runtime control byte')
        flags = source[cursor]
        cursor += 1
        for _ in range(8):
            if len(output) == expanded:
                if flags or cursor != len(source):
                    raise ValueError('Noncanonical packed runtime tail')
                return bytes(output)
            if flags & 1:
                if cursor == len(source):
                    raise ValueError('Truncated runtime literal')
                output.append(source[cursor])
                cursor += 1
            else:
                if len(source) - cursor < 2:
                    raise ValueError('Truncated runtime match')
                word = int.from_bytes(source[cursor:cursor + 2], 'little')
                cursor += 2
                distance, length = (word & 4095) + 1, (word >> 12) + 3
                if distance > len(output) or length > expanded - len(output):
                    raise ValueError('Packed runtime match exceeds its bounds')
                for _ in range(length):
                    output.append(output[-distance])
            flags >>= 1
    if cursor != len(source):
        raise ValueError('Packed runtime has trailing bytes')
    return bytes(output)


def pack(data):
    if not isinstance(data, bytes) or not 1 <= len(data) <= LIMIT:
        raise ValueError('Invalid expanded runtime size')
    positions = defaultdict(lambda: deque(maxlen=64))
    output = bytearray()
    cursor = 0
    while cursor < len(data):
        control = len(output)
        output.append(0)
        for token in range(8):
            if cursor == len(data):
                break
            count, distance = 0, 0
            key = data[cursor:cursor + 3]
            if len(key) == 3:
                for previous in reversed(positions[key]):
                    if cursor - previous > 4096:
                        break
                    length = 3
                    while length < min(18, len(data) - cursor) and data[previous + length] == data[cursor + length]:
                        length += 1
                    if length > count:
                        count, distance = length, cursor - previous
                        if count == 18:
                            break
            if count >= 3:
                output.extend((((count - 3) << 12) | (distance - 1)).to_bytes(2, 'little'))
            else:
                count = 1
                output[control] |= 1 << token
                output.append(data[cursor])
            for at in range(cursor, cursor + count):
                if at + 3 <= len(data):
                    positions[data[at:at + 3]].append(at)
            cursor += count
    result = bytes(output)
    if len(result) > LIMIT or unpack(result, len(data)) != data:
        raise ValueError('Packed runtime exceeds bounds or failed complete readback')
    return result


def pack_compact(data):
    """Minimum encoded bytes for the same bounded LZ1 decoder and match set.

    Account for each eight-token control byte when choosing literals/matches.
    The device grammar, 4 KiB window and 18-byte maximum match stay unchanged.
    """
    from array import array
    if not isinstance(data,bytes) or not 1<=len(data)<=LIMIT:
        raise ValueError('Invalid expanded runtime size')
    positions=defaultdict(lambda:deque(maxlen=4096))
    lengths=bytearray(len(data));distances=array('H',[0])*len(data)
    for cursor in range(len(data)):
        key=data[cursor:cursor+3]
        if len(key)==3:
            for previous in reversed(positions[key]):
                if cursor-previous>4096:break
                length=3
                while length<min(18,len(data)-cursor) and data[previous+length]==data[cursor+length]:length+=1
                if length>lengths[cursor]:
                    lengths[cursor]=length;distances[cursor]=cursor-previous
                    if length==18:break
            positions[key].append(cursor)
    costs=array('I',[0])*((len(data)+1)*8)
    choices=bytearray(len(data)*8)
    for cursor in range(len(data)-1,-1,-1):
        for slot in range(8):
            next_slot=(slot+1)&7
            best=1+costs[(cursor+1)*8+next_slot];chosen=1
            for length in range(3,lengths[cursor]+1):
                cost=2+costs[(cursor+length)*8+next_slot]
                if cost<=best:best=cost;chosen=length
            costs[cursor*8+slot]=best+(slot==0);choices[cursor*8+slot]=chosen
    output=bytearray();cursor=slot=control=0
    while cursor<len(data):
        if slot==0:control=len(output);output.append(0)
        length=choices[cursor*8+slot]
        if length==1:output[control]|=1<<slot;output.append(data[cursor])
        else:output.extend((((length-3)<<12)|(distances[cursor]-1)).to_bytes(2,'little'))
        cursor+=length;slot=(slot+1)&7
    result=bytes(output)
    if len(result)>LIMIT or len(result)!=costs[0] or unpack(result,len(data))!=data:
        raise ValueError('Compact runtime failed bounded complete readback')
    return result
