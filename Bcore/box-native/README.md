实际是box-client-native


当前会指定cmakelist为src/jni/下的CMakeLists.txt(main)
-> main这个包含Dobby的CMakeLists.txt(lib)
以解决Android BuildGradle不能同时两个CMakeLists.txt的问题

./Dobby下内容应该遵循最小修改原则

Native大多是给client用的