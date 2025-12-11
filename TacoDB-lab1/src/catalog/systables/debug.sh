export CXX="c++ -I../../../include -I../../../build/generated_source/.. -I../../../build/generated_source"
export PYTHON3=python3
bash gen_bootstrap_data.sh ../../../build/generated_source/catalog/systables 2>&1 | head -20
