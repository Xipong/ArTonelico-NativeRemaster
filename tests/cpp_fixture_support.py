"""Extract complete C++ scopes for small host-only fixture boundaries."""


def scope(source, signature):
    start = source.index(signature)
    position = source.index('{', start)
    depth = 1
    end = position + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]
