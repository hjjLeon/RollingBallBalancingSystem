import os
Import("env")

def prepare_fs_test_dir(*args, **kwargs):
    test_dir = os.path.join(os.getcwd(), ".pio", "native_fs_test")
    os.makedirs(test_dir, exist_ok=True)
    print(f"[native_fs_setup] test dir: {test_dir}")

env.AddPreAction("test", prepare_fs_test_dir)
