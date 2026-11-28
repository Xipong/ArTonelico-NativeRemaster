"""Source slicing for C++ fixtures that compile selected production bodies."""


def scope(source: str, signature: str) -> str:
    """Return the named brace-balanced definition from a known fixture source."""
    start = source.index(signature)
    opening = source.index('{', start)
    depth = 1
    for end in range(opening + 1, len(source)):
        depth += (source[end] == '{') - (source[end] == '}')
        if not depth:
            return source[start:end + 1]
    raise ValueError('unterminated production function')