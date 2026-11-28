# -*- coding: utf-8 -*-
# 中文注释：Python 2 的 print 语句需要迁移成函数调用。
import sys

message = "print x 出现在字符串里，不能改写"
total = 2
print "total:", total
print total,
print message
sys.stdout.write("done\n")
