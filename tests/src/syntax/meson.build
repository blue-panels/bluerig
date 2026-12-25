foreach name : ['line_local', 'context_rules', 'tokens']
  test(name,
    executable(name, name + '.c', c_args: test_c_args, dependencies: test_src_deps),
    workdir: meson.current_build_dir(),
    suite: 'src/syntax')
endforeach

# the installed rules of a language, read from the source tree
foreach name : ['graphql']
  test(name,
    executable(name, name + '.c',
      c_args: test_c_args + [
        '-DTEST_SYNTAX_DIR="@0@"'.format(meson.project_source_root() / 'misc' / 'syntax'),
      ],
      dependencies: test_src_deps),
    workdir: meson.current_build_dir(),
    suite: 'src/syntax')
endforeach
