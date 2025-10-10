# Day 1: Create and activate environment
cd /home/tina-dell/workspace/opensource/lkl/linux/tools/lkl
python3 -m venv lkl-env
source lkl-env/bin/activate
pip install yamlish junit-xml
make run-tests
deactivate

# Day 2: Come back to work on the project
cd /home/tina-dell/workspace/opensource/lkl/linux/tools/lkl
source lkl-env/bin/activate  # Reactivate!

# All your installed packages are still there
pip list  # Shows yamlish, junit-xml, etc.

make run-tests  # Works immediately

https://blog.csdn.net/gitblog_00017/article/details/147087132
