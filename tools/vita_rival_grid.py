"""Real AI controllers on a host-only single-player grid (no control override)."""


def with_opponents(source):
    # Exercise the same grid builder as the offline console tests. Keep the
    # host-only fixture independent of the selected lap count.
    anchor = '#if defined(__SWITCH__) || defined(__vita__)\n    if(test_rivals>=0){'
    if source.count(anchor) != 1:
        raise ValueError('Unexpected full race setup')
    return source.replace(anchor, '#if 1\n    test_rivals=3;\n    if(test_rivals>=0){')
