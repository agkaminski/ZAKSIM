# Converts any file to a C array: INPUT, OUTPUT, NAME
file(READ ${INPUT} DATA HEX)
string(REGEX REPLACE "(................................)" "\\1\n" DATA "${DATA}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," DATA "${DATA}")
file(WRITE ${OUTPUT}
	"const unsigned char ${NAME}[] = {\n${DATA}};\n\nconst unsigned int ${NAME}Size = sizeof(${NAME});\n")
