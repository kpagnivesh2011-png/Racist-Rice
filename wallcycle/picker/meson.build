project('wallcycle-pick', 'cpp', version: '1.0',
        default_options: ['cpp_std=c++20', 'warning_level=2', 'optimization=2', 'b_ndebug=if-release'])

gtk4 = dependency('gtk4')
gdk_pixbuf = dependency('gdk-pixbuf-2.0')

executable('wallcycle-pick', 'main.cpp',
           dependencies: [gtk4, gdk_pixbuf],
           install: true)

test_logic = executable('test_logic', 'tests/test_logic.cpp',
                        cpp_args: ['-I' + meson.current_source_dir()])
test('logic', test_logic)
