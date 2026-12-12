
# Imagem base com Node.js
FROM node:24-bookworm-slim

# Diretório de trabalho dentro do container
WORKDIR /app

# Copia os arquivos de dependências
COPY package.json package-lock.json ./

# Instala as dependências de produção
RUN npm ci --omit=dev

# Copia os arquivos necessários do backend
COPY index.js firebase.js remoteConfig.js ./

# Define o ambiente de produção
ENV NODE_ENV=production

# Executa a aplicação sem privilégios de root
USER node

# Inicializa o backend
CMD ["node", "index.js"]
